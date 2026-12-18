// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#include "hub.hh"

#include "discovery.hh"
#include "network_scan.hh"
#include "voice_buffer.hh"

#include <nlohmann/json.hpp>
#include <opus.h>
#include <rtc/rtc.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <map>
#include <iomanip>
#include <iterator>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

namespace netmike {

using json = nlohmann::json;
using namespace std::chrono_literals;

char const* toString(SlotState state) {
	switch (state) {
	  case SlotState::Waiting: return "Waiting";
	  case SlotState::Connecting: return "Connecting";
	  case SlotState::Authenticating: return "Authenticating";
	  case SlotState::Negotiating: return "Negotiating";
	  case SlotState::Connected: return "Connected";
	}
	return "?";
}

char const* toString(LogLevel level) {
	switch (level) {
	  case LogLevel::Detail: return "detail";
	  case LogLevel::Info: return "info";
	  case LogLevel::Problem: return "problem";
	}
	return "?";
}

namespace {
	constexpr std::int64_t kHandshakeTimeoutUs = 15'000'000;
	constexpr std::int64_t kRetryUs = 3'000'000;          // After a dropped or failed connection
	constexpr std::int64_t kAuthRetryUs = 30'000'000;     // After the phone failed authentication
	constexpr std::int64_t kBusyRetryUs = 15'000'000;     // After the phone said twice that it has another hub
	constexpr std::int64_t kRefusedRetryUs = 60'000'000;  // After a non-local address
	constexpr std::int64_t kPingIntervalUs = 500'000;
	constexpr std::int64_t kHistoryUs = 12'000'000;
	constexpr std::size_t kMaxHistory = 2400;             // Frames: twice what a phone sends in kHistoryUs
	constexpr std::int64_t kMaxClockUs = std::int64_t{1} << 60;  // No clock gets this far; larger ones could overflow
	constexpr std::size_t kMaxAttempts = 16;  // Connections at once to phones that have not authenticated
	constexpr std::size_t kMaxAttemptsPerHost = 2;  // Of those, to one address: a device advertising many cannot take them all
	// After an address that never answered as a Net Mike (said nothing, or was not there): the wait doubles from kRetryUs
	// up to this. An mDNS name pointing anywhere is not tried every few seconds for ever.
	constexpr std::int64_t kSilentRetryMaxUs = 60'000'000;
	// Messages from one connection waiting for the worker: more are dropped, so that a phone sending faster than the hub
	// can work cannot fill its memory. A phone sends about 100 a second; the worker takes them in well under a second.
	constexpr std::size_t kMaxBacklog = 256;
	constexpr std::size_t kMaxForeignText = 80;  // Characters logged or shown of what another device sent
	constexpr std::int64_t kSnapshotIntervalUs = 50'000;
	constexpr std::int64_t kStatsLogIntervalUs = 5'000'000;
	constexpr std::size_t kClockSamples = 20;
	constexpr std::size_t kMaxBadPackets = 50;
	constexpr std::uint32_t kMaxConcealFrames = 3;  // Longer gaps are skipped rather than filled with made-up sound
	constexpr std::int64_t kAudioLevelHoldUs = 500'000;
	// Fallback network scan (HubOptions::scanFallback, network_scan.hh): how long mDNS gets first, then the intervals
	// between scans while still needed (the last one repeats), and how long an address that answered but not as a
	// Net Mike is left alone
	constexpr std::int64_t kScanFirstDelayUs = 10'000'000;
	constexpr std::int64_t kScanIntervalsUs[] = {30'000'000, 60'000'000, 120'000'000};
	constexpr std::int64_t kScanIgnoreUs = 600'000'000;

	struct OpusDecoderDeleter { void operator()(OpusDecoder* d) const { opus_decoder_destroy(d); } };

	/// Work for the worker thread. Callbacks hold it weakly, so they can outlive the hub safely.
	struct Queue {
		std::mutex mutex;
		std::condition_variable cv;
		std::deque<std::function<void()>> tasks;
		bool closed = false;
	};
	void post(std::weak_ptr<Queue> const& weak, std::function<void()> task) {
		auto q = weak.lock();
		if (!q) return;
		{
			std::lock_guard<std::mutex> l(q->mutex);
			if (q->closed) return;
			q->tasks.push_back(std::move(task));
		}
		q->cv.notify_one();
	}

	/// One connection's messages on their way to the worker (see kMaxBacklog). Shared with its callbacks.
	struct Backlog {
		std::atomic<std::size_t> queued{0}, dropped{0};
	};
	/// Posts a message's work, unless kMaxBacklog of this connection's are waiting already: then drops it. Returns
	/// false if it dropped it.
	bool postMessage(std::weak_ptr<Queue> const& q, std::shared_ptr<Backlog> const& backlog, std::function<void()> task) {
		if (backlog->queued.fetch_add(1) >= kMaxBacklog) {
			backlog->queued.fetch_sub(1);
			backlog->dropped.fetch_add(1);
			return false;
		}
		post(q, [backlog, task = std::move(task)] {
			backlog->queued.fetch_sub(1);
			task();
		});
		return true;
	}

	std::optional<std::string> getString(json const& j, char const* key) {
		auto it = j.find(key);
		if (it == j.end() || !it->is_string()) return std::nullopt;
		return it->get<std::string>();
	}
	std::optional<std::int64_t> getInt(json const& j, char const* key) {
		auto it = j.find(key);
		if (it == j.end() || !it->is_number_integer()) return std::nullopt;
		return it->get<std::int64_t>();
	}
	bool isPlausibleTime(std::int64_t us) { return us > -kMaxClockUs && us < kMaxClockUs; }
	/// What another device sent, for a log line or the status
	std::string foreign(std::string const& text) { return quoteForeign(text, kMaxForeignText); }
	bool isNonce(std::string const& s) {
		return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == std::string::npos;
	}
	std::string endpoint(std::string const& host, std::uint16_t port) {
		bool v6 = host.find(':') != std::string::npos;
		return (v6 ? "[" + host + "]" : host) + ":" + std::to_string(port);
	}
	template <typename T> void closeQuietly(std::shared_ptr<T>& p) {
		if (!p) return;
		p->resetCallbacks();
		try { p->close(); } catch (std::exception const&) {}
		p.reset();
	}
}

struct Hub::Impl {
	struct Connection {
		std::uint64_t id = 0;
		/// From when the phone has proved that it knows the pairing code: anything on the network can look like a phone
		/// until then, and must not keep real ones out
		std::optional<std::size_t> slot;
		std::string peerKey, host;
		std::uint16_t port = 0;
		SlotState state = SlotState::Connecting;
		std::int64_t startedUs = 0;
		std::shared_ptr<rtc::WebSocket> ws;
		std::shared_ptr<rtc::PeerConnection> pc;
		std::shared_ptr<rtc::DataChannel> control, pitch, audio;
		std::string phoneNonce, hubNonce;
		enum class Expect { Challenge, AuthOk, Answer, Nothing } expect = Expect::Challenge;
		bool spoke = false;  ///< Sent a Net Mike signalling message (challenge or error): it is a Net Mike
		bool pcConnected = false, controlOpen = false, pitchOpen = false, audioOpen = false;
		std::string playerName, colour;
		bool joined = false;  ///< Said hello: HubOptions::onPlayer was told it joined, so must be told it left
		// Clock: pending pings and (rtt, offset = phone clock - hub clock) samples
		std::map<std::int64_t, std::int64_t> pings;
		std::int64_t nextPingId = 1, lastPingUs = 0;
		std::int64_t lastHeardUs = 0;  ///< When anything last came from the phone, once connected
		std::deque<std::pair<std::int64_t, std::int64_t>> clockSamples;
		std::optional<std::int64_t> offsetUs, rttUs;
		// Pitch
		bool haveSeq = false;
		std::uint32_t lastSeq = 0;
		std::uint64_t frames = 0, lost = 0, badPackets = 0;
		std::optional<double> ageMs;
		std::deque<PitchPoint> history;
		std::int64_t lastStatsUs = 0;
		// What the phone says it sends
		std::optional<SendMode> phoneMode;
		std::optional<PitchAnalyzer> phoneAnalyzer;
		bool canIdle = false;  ///< Knows SendMode::Idle (it said so in hello; older phones do not)
		bool muted = false;
		bool stateKnown = false;  ///< The phone has said what it sends ("state")
		std::shared_ptr<Backlog> backlog = std::make_shared<Backlog>();
		std::size_t droppedLogged = 0;  ///< backlog->dropped when the log last said so
		// Audio
		std::unique_ptr<OpusDecoder, OpusDecoderDeleter> decoder;
		bool haveAudioSeq = false;
		std::uint32_t lastAudioSeq = 0;
		std::uint64_t audioPackets = 0, audioLost = 0;
		std::optional<double> audioDb;
		std::int64_t lastAudioUs = 0;
		bool sendingAudio() const { return phoneMode == SendMode::Audio && !muted; }
		bool sendingPitch() const { return phoneMode == SendMode::Pitch && !muted; }
	};
	struct Peer {
		std::string label, host;
		std::uint16_t port = 0;
		bool manual = false, present = true;
		bool scanned = false;  ///< Found by the fallback network scan: only an open port until it speaks
		bool busy = false;     ///< Said so the last time
		std::string lastFailure;  ///< Why the last attempt failed, until one authenticates: the same again is a detail
		int silentFailures = 0;   ///< Attempts in a row that it did not answer as a Net Mike (see kSilentRetryMaxUs)
		std::int64_t nextAttemptUs = 0;
		std::optional<std::uint64_t> connection;
	};
	struct Slot {
		std::shared_ptr<Connection> conn;
		std::string lastError;
		SendMode mode = SendMode::Pitch;  // What this slot asks its phone for
	};

	HubOptions opt;
	std::shared_ptr<Queue> queue = std::make_shared<Queue>();
	std::thread worker;
	std::atomic<bool> quit{false};
	// Worker-owned state: only the worker thread touches these
	std::size_t slotCount = 0;
	std::vector<Slot> slots = std::vector<Slot>(kMaxSlots);
	std::map<std::string, Peer> peers;
	std::map<std::uint64_t, std::shared_ptr<Connection>> connections;
	std::uint64_t nextConnId = 1;
	std::int64_t lastSnapshotUs = 0;
	std::unique_ptr<Browser> browser;
	// Fallback network scan (network_scan.hh). The worker owns these; the destructor joins scanThread once the worker
	// has stopped, after setting scanCancel.
	std::thread scanThread;
	std::atomic<bool> scanCancel{false};
	bool scanRunning = false;
	std::int64_t scanNeededSinceUs = 0;  // When the fallback last became needed; 0 while it is not
	std::int64_t nextScanUs = 0;
	std::size_t scansSinceNeeded = 0;    // Picks the interval
	std::size_t scansTotal = 0;
	std::int64_t lastScanEndUs = 0;
	std::size_t lastScanFound = 0;
	std::map<std::string, std::int64_t> scanIgnored;  // Endpoint -> until when: its port was open, but not a Net Mike
	// Shared with the audio output thread
	std::mutex audioMutex;
	std::vector<VoiceBuffer> voices;  // By slot; kMaxSlots of them, from the constructor on
	std::vector<float> mixScratch;    // mixAudio()'s caller only
	// Published for the UI
	mutable std::mutex viewMutex;
	HubView published;
	// Newest pitch frame and colour by slot, for latestPitch() and slotColour()
	mutable std::mutex latestMutex;
	std::vector<std::optional<PitchPoint>> latest = std::vector<std::optional<PitchPoint>>(kMaxSlots);
	std::vector<std::string> latestColour = std::vector<std::string>(kMaxSlots);

	void setLatestColour(std::size_t slot, std::string const& colour) {
		std::lock_guard<std::mutex> l(latestMutex);
		if (slot < latestColour.size()) latestColour[slot] = colour;
	}

	void setLatest(std::size_t slot, std::optional<PitchPoint> point) {
		std::lock_guard<std::mutex> l(latestMutex);
		if (slot < latest.size()) latest[slot] = point;
	}

	void log(std::string const& msg, LogLevel level = LogLevel::Detail) {
		if (opt.logWithLevel) opt.logWithLevel(level, msg);
		else if (opt.log) opt.log(msg);
	}

	/// Tells HubOptions::onPlayer that the player of c has left, if it was told that one joined
	void left(Connection& c) {
		if (!c.joined) return;
		c.joined = false;
		if (opt.onPlayer) opt.onPlayer(*c.slot, c.playerName, false);
	}
	void post(std::function<void()> task) { netmike::post(queue, std::move(task)); }

	/// What a connection's log lines start with: its slot, once it has one
	static std::string title(Connection const& c) {
		return c.slot ? "Slot " + std::to_string(*c.slot + 1) : "Phone " + endpoint(c.host, c.port);
	}

	std::optional<std::size_t> freeSlot() const {
		for (std::size_t i = 0; i < slotCount; ++i) if (!slots[i].conn) return i;
		return std::nullopt;
	}
	/// Shown with a free slot: why the last attempt to fill one failed
	void setFreeSlotError(std::string const& why) { if (auto i = freeSlot()) slots[*i].lastError = why; }

	/// Null if it has ended. Hold on to the result while using the connection: fail() drops the hub's own references.
	std::shared_ptr<Connection> find(std::uint64_t id) const {
		auto it = connections.find(id);
		return it == connections.end() ? nullptr : it->second;
	}

	void run() {
		while (!quit) {
			std::deque<std::function<void()>> tasks;
			{
				std::unique_lock<std::mutex> l(queue->mutex);
				queue->cv.wait_for(l, 20ms, [&] { return !queue->tasks.empty() || quit; });
				tasks.swap(queue->tasks);
			}
			for (auto& task: tasks) {
				try { task(); } catch (std::exception const& e) { log(std::string("Worker task failed: ") + e.what(), LogLevel::Problem); }
			}
			try { tick(); } catch (std::exception const& e) { log(std::string("Worker tick failed: ") + e.what(), LogLevel::Problem); }
		}
		for (auto& [id, conn]: connections) {
			teardown(*conn);
			left(*conn);
		}
		connections.clear();
	}

	// ---- Scheduling ----

	void tick() {
		std::int64_t now = nowUs();
		for (auto& [id, conn]: std::map(connections)) {  // Copy: failing erases from the map
			Connection& c = *conn;
			if (c.state != SlotState::Connected) {
				if (now - c.startedUs > kHandshakeTimeoutUs) fail(c, "handshake timed out", kRetryUs);
				continue;
			}
			// A phone out of Wi-Fi range closes nothing, and ICE's own timeouts take over 10 s
			if (now - c.lastHeardUs > kPhoneSilenceLimitUs) {
				fail(c, "no word from the phone for " + std::to_string((now - c.lastHeardUs) / 1'000'000) + " s", kRetryUs);
				continue;
			}
			if (now - c.lastPingUs >= kPingIntervalUs) sendPing(c, now);
			if (now - c.lastStatsUs >= kStatsLogIntervalUs) logStats(c, now);
		}
		attemptPeers(now);
		scheduleScan(now);
		if (now - lastSnapshotUs >= kSnapshotIntervalUs) publish(now);
	}

	/// Connects to phones while a slot is free. Several at once, whatever the number of free slots: the first to
	/// authenticate get them (see takeSlot).
	void attemptPeers(std::int64_t now) {
		if (!freeSlot()) return;
		std::size_t attempts = 0;
		std::map<std::string, std::size_t> perHost;
		for (auto const& [id, conn]: connections) {
			if (conn->slot) continue;
			++attempts;
			++perHost[conn->host];
		}
		// The longest due first, and so new ones before any that have been tried: a lot of false ones cannot keep a
		// real one waiting for long
		std::vector<std::map<std::string, Peer>::iterator> due;
		for (auto it = peers.begin(); it != peers.end(); ++it) {
			Peer const& p = it->second;
			if (p.present && !p.connection && now >= p.nextAttemptUs) due.push_back(it);
		}
		std::stable_sort(due.begin(), due.end(), [](auto a, auto b) { return a->second.nextAttemptUs < b->second.nextAttemptUs; });
		for (auto it: due) {
			if (attempts >= kMaxAttempts) break;
			if (sameEndpointElsewhere(it->first, it->second) || perHost[it->second.host] >= kMaxAttemptsPerHost) continue;
			if (connect(it->first, it->second, now)) {
				++attempts;
				++perHost[it->second.host];
			}
		}
	}

	/// Gives a phone that has authenticated a free slot; false if there is none. With the last one, the attempts to
	/// connect to other phones end: they are tried again once a slot is free.
	bool takeSlot(std::shared_ptr<Connection> const& conn) {
		auto const slot = freeSlot();
		if (!slot) return false;
		conn->slot = slot;
		slots[*slot].conn = conn;
		slots[*slot].lastError.clear();
		{
			std::lock_guard<std::mutex> l(audioMutex);
			voices[*slot].resetUnderruns();
		}
		if (!freeSlot()) endAttempts();
		return true;
	}
	void endAttempts() {
		for (auto& [id, conn]: std::map(connections)) if (!conn->slot) fail(*conn, "no free slot any more", 0);
	}

	/// The same phone can be known twice (mDNS and --peer, or mDNS and a scan): connect to it only once, and to a
	/// scanned address only if nothing else knows it.
	bool sameEndpointElsewhere(std::string const& key, Peer const& peer) const {
		for (auto const& [otherKey, other]: peers) {
			if (otherKey == key || other.host != peer.host || other.port != peer.port) continue;
			if (other.connection || (peer.scanned && other.present && !other.scanned)) return true;
		}
		return false;
	}

	// ---- Fallback network scan (see network_scan.hh: a last resort) ----

	/// Starts a scan when it is needed: a slot is free and mDNS has found no phone (HubOptions::scanFallback).
	void scheduleScan(std::int64_t now) {
		if (scanRunning) return;
		bool const mdnsFound = std::any_of(peers.begin(), peers.end(), [](auto const& p) { return p.second.present && p.first.rfind("mdns:", 0) == 0; });
		if (!opt.scanFallback || !freeSlot() || mdnsFound) {
			scanNeededSinceUs = 0;
			return;
		}
		if (!scanNeededSinceUs) {
			scanNeededSinceUs = now;
			scansSinceNeeded = 0;
			nextScanUs = now + kScanFirstDelayUs;
		}
		if (now < nextScanUs) return;
		std::string why;
		if (!opt.mdns) why = "mDNS is off";
		else if (!browser || !browser->available()) why = "mDNS is unavailable (" + (browser ? browser->error() : std::string("not started")) + ")";
		else why = "mDNS has found no Net Mike in " + std::to_string((now - scanNeededSinceUs) / 1'000'000) + " s";
		startScan(why + ", and a slot is free");
	}

	void startScan(std::string const& why) {
		if (scanRunning) return;
		if (scanThread.joinable()) scanThread.join();  // The last one, finished
		scanRunning = true;
		++scansTotal;
		log("Network scan #" + std::to_string(scansTotal) + " starting. FALLBACK ONLY, because " + why + ": trying TCP port "
		  + std::to_string(kDefaultPort) + " on the local network to find phones that mDNS has not (see network_scan.hh)", LogLevel::Info);
		std::weak_ptr<Queue> q = queue;
		scanThread = std::thread([this, q] {
			auto line = [this, q](std::string const& text) { netmike::post(q, [this, text] { log("Network scan: " + text); }); };
			ScanResult r = scanForPhones(kDefaultPort, scanCancel, line);
			netmike::post(q, [this, r = std::move(r)] { scanDone(r); });
		});
	}

	void scanDone(ScanResult const& r) {
		std::int64_t const now = nowUs();
		scanRunning = false;
		++scansSinceNeeded;
		lastScanEndUs = now;
		std::set<std::string> found;
		if (!r.error.empty()) {
			log("Network scan #" + std::to_string(scansTotal) + " could not run: " + r.error, LogLevel::Problem);
		} else {
			std::string list;
			for (std::string const& host: r.open) {
				std::string const ep = endpoint(host, kDefaultPort);
				list += (list.empty() ? "" : ", ") + ep;
				auto ignored = scanIgnored.find(ep);
				if (ignored != scanIgnored.end() && now < ignored->second) {
					list += " (not a Net Mike, ignored)";
					continue;
				}
				if (ignored != scanIgnored.end()) scanIgnored.erase(ignored);
				found.insert(host);
			}
			std::ostringstream secs;
			secs << std::fixed << std::setprecision(1) << static_cast<double>(r.elapsedUs) / 1e6;
			log("Network scan #" + std::to_string(scansTotal) + " finished in " + secs.str() + " s: " + std::to_string(r.probed) + " addresses tried, port open on " + std::to_string(r.open.size())
			  + (list.empty() ? "" : ": " + list), LogLevel::Info);
		}
		lastScanFound = found.size();
		// Scanned peers this scan did not find again are gone, once not connected
		for (auto it = peers.begin(); it != peers.end();) {
			Peer& p = it->second;
			if (p.scanned && p.present && !found.count(p.host)) {
				log("Network scan: " + p.label + " no longer answers");
				p.present = false;
				if (!p.connection) { it = peers.erase(it); continue; }
			}
			++it;
		}
		for (std::string const& host: found) {
			std::string const ep = endpoint(host, kDefaultPort);
			auto [it, inserted] = peers.try_emplace("scan:" + ep);
			Peer& p = it->second;
			if (inserted) log("Network scan: trying " + ep + " as a Net Mike");
			p.label = ep;
			p.host = host;
			p.port = kDefaultPort;
			p.scanned = true;
			p.present = true;
		}
		std::size_t const step = std::min(scansSinceNeeded, std::size(kScanIntervalsUs)) - 1;
		nextScanUs = now + kScanIntervalsUs[step];
		if (scanNeededSinceUs)
			log("Network scan: next in " + std::to_string(kScanIntervalsUs[step] / 1'000'000) + " s, if mDNS has still found no Net Mike and a slot is still free");
	}

	void scanNow() {
		if (scanRunning) { log("Network scan requested, but one is already running"); return; }
		startScan("it was asked for (Hub::scanNow)");
	}

	void setSlotCount(std::size_t count) {
		count = std::min(count, kMaxSlots);
		if (count == slotCount) return;
		log("Accepting " + std::to_string(count) + " Net Mike connection(s)" + (count == 0 ? " (not accepting)" : ""), LogLevel::Info);
		for (std::size_t i = count; i < slotCount; ++i) {
			if (slots[i].conn) fail(*slots[i].conn, "slot removed", 0);
			slots[i].lastError.clear();
		}
		slotCount = count;
		if (!freeSlot()) endAttempts();
	}

	void peerFound(ServiceInfo const& info, bool manual) {
		std::string key = (manual ? "peer:" : "mdns:") + (manual ? endpoint(info.host, info.port) : info.name);
		auto [it, inserted] = peers.try_emplace(key);
		Peer& p = it->second;
		if (inserted || p.host != info.host || p.port != info.port) {
			log("Found Net Mike " + (manual ? std::string("(manual) ") : foreign(info.name) + " ") + "at " + endpoint(info.host, info.port), LogLevel::Info);
			p.nextAttemptUs = 0;  // What went wrong at another address says nothing about this one
			p.silentFailures = 0;
		}
		p.label = manual ? endpoint(info.host, info.port) : info.name;
		p.host = info.host;
		p.port = info.port;
		p.manual = manual;
		p.present = true;
	}

	void peerLost(std::string const& name) {
		auto it = peers.find("mdns:" + name);
		if (it == peers.end()) return;
		log("Net Mike " + foreign(name) + " is no longer advertised", LogLevel::Info);
		it->second.present = false;
		if (!it->second.connection) peers.erase(it);  // A live connection keeps going until it drops
	}

	// ---- Connection lifecycle ----

	/// False if it must not connect to that address.
	bool connect(std::string const& key, Peer& peer, std::int64_t now) {
		std::string where = endpoint(peer.host, peer.port);
		if (!isLocalAddress(peer.host)) {
			log("Refusing " + where + ": not a local network address", LogLevel::Problem);
			setFreeSlotError("refused " + where + " (not local)");
			peer.nextAttemptUs = now + kRefusedRetryUs;
			return false;
		}
		auto conn = std::make_shared<Connection>();
		Connection& c = *conn;
		c.id = nextConnId++;
		c.peerKey = key;
		c.host = peer.host;
		c.port = peer.port;
		c.startedUs = now;
		connections[c.id] = conn;
		peer.connection = c.id;
		log(title(c) + ": connecting");

		rtc::WebSocket::Configuration cfg;
		// The phone's certificate is self-signed and cannot be verified. TLS still hides the signalling from passive
		// listeners; authenticity comes from the HMAC handshake, which binds the DTLS fingerprints in the SDP.
		cfg.disableTlsVerification = true;
		cfg.connectionTimeout = 5000ms;
		cfg.maxMessageSize = kMaxSignallingMessage;
		c.ws = std::make_shared<rtc::WebSocket>(cfg);
		std::weak_ptr<Queue> q = queue;
		auto id = c.id;
		c.ws->onOpen([this, q, id] { netmike::post(q, [this, id] { if (auto const cur = find(id)) wsOpen(*cur); }); });
		c.ws->onMessage([this, q, id, backlog = c.backlog](rtc::message_variant m) {
			if (auto* text = std::get_if<std::string>(&m)) {
				postMessage(q, backlog, [this, id, s = std::move(*text)] { if (auto const cur = find(id)) signal(cur, s); });
			}
		});
		c.ws->onError([this, q, id](std::string e) { netmike::post(q, [this, id, e] { if (auto const cur = find(id)) fail(*cur, "signalling error: " + e, kRetryUs); }); });
		// The phone closes signalling as soon as it has all the data channels, which can be before they have opened
		// here: once the authenticated answer is in, signalling is done with, and kHandshakeTimeoutUs covers the rest
		c.ws->onClosed([this, q, id] {
			netmike::post(q, [this, id] {
				if (auto const cur = find(id); cur && cur->state != SlotState::Connected && cur->expect != Connection::Expect::Nothing)
					fail(*cur, "signalling connection closed", kRetryUs);
			});
		});
		c.ws->open("wss://" + where + kWebSocketPath);
		return true;
	}

	void wsOpen(Connection& c) {
		log(title(c) + ": signalling open, waiting for challenge");
		c.state = SlotState::Authenticating;
	}

	/// Exceptions (a closing socket) propagate to the task runner; the close callback then fails the connection.
	void sendSignal(Connection& c, json const& j) {
		if (c.ws) c.ws->send(j.dump());
	}

	void signal(std::shared_ptr<Connection> const& conn, std::string const& text) {
		Connection& c = *conn;
		json j = json::parse(text, nullptr, false);
		if (j.is_discarded() || !j.is_object()) return fail(c, "malformed signalling message", kRetryUs);
		std::string type = getString(j, "t").value_or("");
		if (type == "error") {
			c.spoke = true;  // A Net Mike refusing (busy, or another pairing code) is still a Net Mike
			std::string const said = getString(j, "message").value_or("unspecified");
			std::string const msg = sanitiseName(said, kMaxForeignText);
			std::int64_t retryUs = msg == "authentication failed" ? kAuthRetryUs : kRetryUs;
			if (auto p = peers.find(c.peerKey); p != peers.end()) {
				// The first time, it may only not have noticed yet that its connection to this hub has gone
				if (msg == "busy" && p->second.busy) retryUs = kBusyRetryUs;
				p->second.busy = msg == "busy";
			}
			return fail(c, "phone refused: " + foreign(said), retryUs);
		}
		using Expect = Connection::Expect;
		if (type == "challenge" && c.expect == Expect::Challenge) {
			c.spoke = true;
			auto nonce = getString(j, "nonce");
			if (getInt(j, "v").value_or(0) != kProtocolVersion) return fail(c, "unsupported protocol version", kAuthRetryUs);
			if (!nonce || !isNonce(*nonce)) return fail(c, "bad challenge", kRetryUs);
			c.phoneNonce = *nonce;
			c.hubNonce = randomNonce();
			sendSignal(c, {{"t", "auth"}, {"nonce", c.hubNonce}, {"mac", mac(opt.pairingCode, "hub-auth", {c.phoneNonce, c.hubNonce})}});
			c.expect = Expect::AuthOk;
			log(title(c) + ": challenge received, proof sent");
		} else if (type == "auth-ok" && c.expect == Expect::AuthOk) {
			auto m = getString(j, "mac");
			if (!m || !macEqual(*m, mac(opt.pairingCode, "phone-auth", {c.phoneNonce, c.hubNonce})))
				return fail(c, "phone failed authentication (different pairing code?)", kAuthRetryUs);
			if (!takeSlot(conn)) return fail(c, "no free slot any more", 0);
			if (auto p = peers.find(c.peerKey); p != peers.end()) {
				p->second.busy = false;
				p->second.lastFailure.clear();
			}
			log(title(c) + ": phone " + endpoint(c.host, c.port) + " authenticated, creating peer connection");
			c.state = SlotState::Negotiating;
			c.expect = Expect::Answer;
			startPeerConnection(c);
		} else if (type == "answer" && c.expect == Expect::Answer) {
			auto sdp = getString(j, "sdp");
			auto m = getString(j, "mac");
			if (!sdp || !m || !macEqual(*m, mac(opt.pairingCode, "answer", {c.phoneNonce, c.hubNonce, *sdp})))
				return fail(c, "answer failed authentication", kAuthRetryUs);
			c.expect = Expect::Nothing;
			log(title(c) + ": authenticated answer received");
			try {
				c.pc->setRemoteDescription(rtc::Description(usableCandidatesOnly(*sdp, c.host), "answer"));
			} catch (std::exception const& e) {
				return fail(c, std::string("bad answer: ") + e.what(), kRetryUs);
			}
		} else {
			fail(c, "unexpected signalling message " + foreign(type), kRetryUs);
		}
	}

	void startPeerConnection(Connection& c) {
		// No ICE servers: only host candidates, so the connection cannot leave the local network.
		rtc::Configuration cfg;
		cfg.maxMessageSize = 16 * 1024;
		c.pc = std::make_shared<rtc::PeerConnection>(cfg);
		std::weak_ptr<Queue> q = queue;
		auto id = c.id;
		c.pc->onStateChange([this, q, id](rtc::PeerConnection::State s) {
			netmike::post(q, [this, id, s] { if (auto const cur = find(id)) pcState(*cur, s); });
		});
		c.pc->onGatheringStateChange([this, q, id](rtc::PeerConnection::GatheringState s) {
			if (s == rtc::PeerConnection::GatheringState::Complete)
				netmike::post(q, [this, id] { if (auto const cur = find(id)) sendOffer(*cur); });
		});
		c.control = c.pc->createDataChannel(kControlLabel);  // Reliable, ordered
		rtc::DataChannelInit pitchInit;
		pitchInit.reliability.unordered = true;
		pitchInit.reliability.maxRetransmits = 0;  // Late pitch data is useless; the next packet repeats it anyway
		c.pitch = c.pc->createDataChannel(kPitchLabel, pitchInit);

		c.control->onOpen([this, q, id] { netmike::post(q, [this, id] { if (auto const cur = find(id)) { cur->controlOpen = true; maybeConnected(*cur); } }); });
		auto const backlog = c.backlog;
		c.control->onMessage([this, q, id, backlog](rtc::message_variant m) {
			if (auto* text = std::get_if<std::string>(&m))
				postMessage(q, backlog, [this, id, s = std::move(*text)] { if (auto const cur = find(id)) control(*cur, s); });
		});
		c.control->onClosed([this, q, id] { netmike::post(q, [this, id] { if (auto const cur = find(id)) fail(*cur, "control channel closed", kRetryUs); }); });
		c.pitch->onOpen([this, q, id] { netmike::post(q, [this, id] { if (auto const cur = find(id)) { cur->pitchOpen = true; maybeConnected(*cur); } }); });
		c.pitch->onMessage([this, q, id, backlog](rtc::message_variant m) {
			if (auto* bin = std::get_if<rtc::binary>(&m))
				postMessage(q, backlog, [this, id, b = std::move(*bin), at = nowUs()] { if (auto const cur = find(id)) pitch(*cur, b, at); });
		});
		c.pitch->onClosed([this, q, id] { netmike::post(q, [this, id] { if (auto const cur = find(id)) fail(*cur, "pitch channel closed", kRetryUs); }); });
		c.audio = c.pc->createDataChannel(kAudioLabel, pitchInit);  // Unordered, no retransmits, like pitch
		c.audio->onOpen([this, q, id] { netmike::post(q, [this, id] { if (auto const cur = find(id)) { cur->audioOpen = true; maybeConnected(*cur); } }); });
		c.audio->onMessage([this, q, id, backlog](rtc::message_variant m) {
			if (auto* bin = std::get_if<rtc::binary>(&m))
				postMessage(q, backlog, [this, id, b = std::move(*bin), at = nowUs()] { if (auto const cur = find(id)) audio(*cur, b, at); });
		});
		c.audio->onClosed([this, q, id] { netmike::post(q, [this, id] { if (auto const cur = find(id)) fail(*cur, "audio channel closed", kRetryUs); }); });
		// Creating the channels starts negotiation; the offer is sent once candidate gathering completes.
	}

	void sendOffer(Connection& c) {
		auto desc = c.pc->localDescription();
		if (!desc) return fail(c, "no local description", kRetryUs);
		std::string sdp = usableCandidatesOnly(*desc, c.host);
		sendSignal(c, {{"t", "offer"}, {"sdp", sdp}, {"mac", mac(opt.pairingCode, "offer", {c.phoneNonce, c.hubNonce, sdp})}});
		log(title(c) + ": authenticated offer sent");
	}

	void pcState(Connection& c, rtc::PeerConnection::State s) {
		using S = rtc::PeerConnection::State;
		if (s == S::Connected) {
			std::string remote = c.pc->remoteAddress().value_or("?");
			if (!isLocalAddress(hostOf(remote))) return fail(c, "peer connected from non-local address " + remote, kRefusedRetryUs);
			rtc::Candidate local, rem;
			std::string pair;
			if (c.pc->getSelectedCandidatePair(&local, &rem)) pair = std::string(local) + "  <->  " + std::string(rem);
			log(title(c) + ": DTLS/ICE connected to " + remote + (pair.empty() ? "" : "; pair: " + pair));
			c.pcConnected = true;
			maybeConnected(c);
		} else if (s == S::Disconnected || s == S::Failed || s == S::Closed) {
			std::ostringstream oss;
			oss << "peer connection " << s;
			fail(c, oss.str(), kRetryUs);
		}
	}

	void maybeConnected(Connection& c) {
		if (c.state == SlotState::Connected || !c.pcConnected || !c.controlOpen || !c.pitchOpen || !c.audioOpen) return;
		c.state = SlotState::Connected;
		c.lastStatsUs = c.lastHeardUs = nowUs();
		closeQuietly(c.ws);  // Signalling is done
		log(title(c) + ": connected; signalling closed");
		sendPing(c, nowUs());
		if (modeFor(c) != SendMode::Pitch) sendMode(c);  // Phones start in pitch mode
	}

	void control(Connection& c, std::string const& text) {
		c.lastHeardUs = nowUs();
		json j = json::parse(text, nullptr, false);
		if (j.is_discarded() || !j.is_object()) return;
		std::string type = getString(j, "t").value_or("");
		if (type == "hello") {
			std::string name = sanitiseName(getString(j, "name").value_or(""));
			if (name.empty()) name = "Player " + std::to_string(*c.slot + 1);
			std::string wanted = getString(j, "colour").value_or("");
			c.colour = assignColour(c, wanted);
			c.playerName = name;
			setLatestColour(*c.slot, c.colour);
			if (!c.joined) {
				c.joined = true;
				if (opt.onPlayer) opt.onPlayer(*c.slot, c.playerName, true);
			}
			log(title(c) + ": hello from \"" + name + "\", colour " + c.colour
			  + (parseColour(wanted) != parseColour(c.colour) ? " (asked for " + foreign(wanted) + ")" : "") + ", analyzer " + foreign(getString(j, "analyzer").value_or("?")));
			c.phoneAnalyzer = parsePitchAnalyzer(getString(j, "analyzer").value_or("")).value_or(PitchAnalyzer::Performous);
			// Which analyses it can run: older phones do not say, and run Performous' only
			bool canRun = opt.analyzer == PitchAnalyzer::Performous;
			if (auto list = j.find("analyzers"); list != j.end() && list->is_array()) {
				for (auto const& a: *list) if (a.is_string() && parsePitchAnalyzer(a.get<std::string>()) == opt.analyzer) canRun = true;
			}
			try {
				if (c.control) c.control->send(json{{"t", "welcome"}, {"slot", *c.slot + 1}, {"colour", c.colour}}.dump());
				if (c.control && canRun && c.phoneAnalyzer != opt.analyzer) c.control->send(json{{"t", "analyzer"}, {"name", toString(opt.analyzer)}}.dump());
			} catch (std::exception const& e) {
				return fail(c, std::string("welcome failed: ") + e.what(), kRetryUs);
			}
			if (!canRun)
				log(title(c) + ": this phone cannot run " + toString(opt.analyzer) + " (an older app?); it sends "
				  + toString(*c.phoneAnalyzer) + "'s pitch", LogLevel::Info);
			// Which modes it knows: older phones do not say, and know pitch and audio only
			if (auto list = j.find("modes"); list != j.end() && list->is_array()) {
				for (auto const& m: *list) if (m.is_string() && parseSendMode(m.get<std::string>()) == SendMode::Idle) c.canIdle = true;
			}
			if (slots[*c.slot].mode == SendMode::Idle) {
				if (!c.canIdle) log(title(c) + ": this phone cannot idle (an older app?); it sends pitch instead");
				else if (c.state == SlotState::Connected) sendMode(c);  // Else maybeConnected() does
			}
		} else if (type == "pong") {
			auto pid = getInt(j, "id");
			auto t2 = getInt(j, "t2");
			if (!pid || !t2 || !isPlausibleTime(*t2)) return;
			auto it = c.pings.find(*pid);
			if (it == c.pings.end()) return;
			std::int64_t t1 = it->second, t3 = nowUs();
			c.pings.erase(c.pings.begin(), std::next(it));
			std::int64_t rtt = t3 - t1;
			c.clockSamples.emplace_back(rtt, *t2 - (t1 + t3) / 2);
			if (c.clockSamples.size() > kClockSamples) c.clockSamples.pop_front();
			// The sample with the shortest round trip has the least room for asymmetric delay
			auto best = std::min_element(c.clockSamples.begin(), c.clockSamples.end());
			c.rttUs = best->first;
			c.offsetUs = best->second;
		} else if (type == "state") {
			if (auto a = parsePitchAnalyzer(getString(j, "analyzer").value_or("")); a && a != c.phoneAnalyzer) {
				c.phoneAnalyzer = a;
				log(title(c) + ": phone runs pitch analysis " + toString(*a));
			}
			auto m = parseSendMode(getString(j, "mode").value_or(""));
			auto mu = j.find("muted");
			if (!m || mu == j.end() || !mu->is_boolean()) return;
			bool const wasPitch = c.sendingPitch(), wasAudio = c.sendingAudio();
			bool const changed = c.phoneMode != m || c.muted != mu->get<bool>();
			// Muting or unmuting is news; what the phone sends at first is not
			bool const mutedChanged = c.stateKnown && c.muted != mu->get<bool>();
			c.stateKnown = true;
			c.phoneMode = *m;
			c.muted = mu->get<bool>();
			// Frames not sent in the meantime are not lost: restart the sequence checks when sending resumes
			if (c.sendingPitch() && !wasPitch) c.haveSeq = false;
			if (!c.sendingPitch()) setLatest(*c.slot, std::nullopt);
			if (!c.sendingAudio()) {
				c.haveAudioSeq = false;
				c.audioDb.reset();
				if (wasAudio) flushAudio(c);
			}
			if (changed) {
				log(title(c) + ": phone is " + (c.muted ? std::string("muted") : *m == SendMode::Idle ? std::string("idle") : std::string("sending ") + toString(*m))
				  + (!c.muted && *m != slots[*c.slot].mode ? std::string(" (asked for ") + toString(slots[*c.slot].mode) + ")" : ""),
				  mutedChanged ? LogLevel::Info : LogLevel::Detail);
			}
		}
	}

	void setMode(std::size_t slot, SendMode mode) {
		if (slot >= kMaxSlots || slots[slot].mode == mode) return;
		slots[slot].mode = mode;
		log("Slot " + std::to_string(slot + 1) + ": asking for " + toString(mode));
		if (mode != SendMode::Audio && slots[slot].conn) flushAudio(*slots[slot].conn);  // Not even what is queued
		if (mode == SendMode::Idle) setLatest(slot, std::nullopt);
		if (slots[slot].conn && slots[slot].conn->state == SlotState::Connected) sendMode(*slots[slot].conn);
	}

	/// What to ask this phone for: what its slot wants, but pitch instead of idle from a phone that does not know idle.
	/// Such a phone would ignore the message, and go on sending its voice if that is what it was doing.
	SendMode modeFor(Connection const& c) const {
		SendMode const mode = slots[*c.slot].mode;
		return mode == SendMode::Idle && !c.canIdle ? SendMode::Pitch : mode;
	}

	void sendMode(Connection& c) {
		if (!c.control) return;
		try {
			c.control->send(json{{"t", "mode"}, {"mode", toString(modeFor(c))}}.dump());
		} catch (std::exception const& e) {
			fail(c, std::string("mode change failed: ") + e.what(), kRetryUs);
		}
	}

	// ---- Audio ----

	void audio(Connection& c, rtc::binary const& bin, std::int64_t arrivalUs) {
		c.lastHeardUs = std::max(c.lastHeardUs, arrivalUs);
		std::uint32_t seq = 0;
		std::int64_t captureUs = 0;
		std::uint8_t const* opus = nullptr;
		std::size_t size = 0;
		if (!decodeAudioPacket(bin.data(), bin.size(), seq, captureUs, opus, size)) {
			if (++c.badPackets > kMaxBadPackets) fail(c, "too many malformed audio packets", kRetryUs);
			return;
		}
		// Stragglers from before a switch or mute; and voice the game has not asked for (while singing, say), whatever the
		// phone says it sends
		if (!c.sendingAudio() || slots[*c.slot].mode != SendMode::Audio) return;
		if (!c.decoder) {
			int err = OPUS_OK;
			c.decoder.reset(opus_decoder_create(kAudioRate, 1, &err));
			if (err != OPUS_OK || !c.decoder) return fail(c, std::string("Opus decoder: ") + opus_strerror(err), kRetryUs);
		}
		float pcm[kAudioFrameSamples];
		auto play = [&](int samples) { if (samples > 0) pushAudio(c, pcm, static_cast<std::size_t>(samples)); };
		if (c.haveAudioSeq) {
			auto ahead = static_cast<std::int32_t>(seq - c.lastAudioSeq);
			if (ahead <= 0) return;  // Late: its moment has passed
			if (ahead > 1 && ahead < 1000) {
				auto missing = static_cast<std::uint32_t>(ahead - 1);
				c.audioLost += missing;
				if (missing <= kMaxConcealFrames) {
					// Made-up sound for all but the last missing frame; that one is in this packet's FEC data
					for (std::uint32_t k = 1; k < missing; ++k)
						play(opus_decode_float(c.decoder.get(), nullptr, 0, pcm, kAudioFrameSamples, 0));
					play(opus_decode_float(c.decoder.get(), opus, static_cast<opus_int32>(size), pcm, kAudioFrameSamples, 1));
				}
			}
		}
		c.haveAudioSeq = true;
		c.lastAudioSeq = seq;
		int samples = opus_decode_float(c.decoder.get(), opus, static_cast<opus_int32>(size), pcm, kAudioFrameSamples, 0);
		if (samples <= 0) {
			if (++c.badPackets > kMaxBadPackets) fail(c, "too many undecodable audio packets", kRetryUs);
			return;
		}
		++c.audioPackets;
		c.lastAudioUs = arrivalUs;
		double sum = 0.0;
		for (int i = 0; i < samples; ++i) sum += static_cast<double>(pcm[i]) * pcm[i];
		double db = 10.0 * std::log10(std::max(sum / samples, 1e-10));
		c.audioDb = c.audioDb ? 0.8 * *c.audioDb + 0.2 * db : db;
		play(samples);
	}

	void pushAudio(Connection const& c, float const* pcm, std::size_t n) {
		std::lock_guard<std::mutex> l(audioMutex);
		voices[*c.slot].push(pcm, n);
	}

	void flushAudio(Connection const& c) {
		if (!c.slot) return;
		std::lock_guard<std::mutex> l(audioMutex);
		voices[*c.slot].end();
	}

	std::uint64_t audioUnderruns(std::size_t slot) {
		std::lock_guard<std::mutex> l(audioMutex);
		return voices[slot].underruns();
	}

	void readAudio(std::size_t slot, float* out, std::size_t frames) {
		if (slot >= voices.size()) { std::fill(out, out + frames, 0.0f); return; }
		std::lock_guard<std::mutex> l(audioMutex);
		voices[slot].read(out, frames);
	}

	void mixAudio(float* out, std::size_t frames) {
		std::fill(out, out + frames, 0.0f);
		mixScratch.resize(frames);  // Allocates only when the caller asks for more than ever before
		for (std::size_t slot = 0; slot < voices.size(); ++slot) {
			readAudio(slot, mixScratch.data(), frames);
			for (std::size_t i = 0; i < frames; ++i) out[i] += mixScratch[i];
		}
		for (std::size_t i = 0; i < frames; ++i) out[i] = std::clamp(out[i], -1.0f, 1.0f);
	}

	/// What the phone asked for ("#rrggbb"; kDefaultColour if it is not that), unless it looks too like another
	/// phone's colour or one the hardware microphones show: then the nearest colour that does not (see
	/// distinctColour). As "#rrggbb".
	std::string assignColour(Connection const& c, std::string const& wanted) {
		std::vector<std::uint32_t> taken = opt.reservedColours;
		for (auto const& [id, other]: connections) {
			if (other.get() == &c) continue;
			if (auto rgb = parseColour(other->colour)) taken.push_back(*rgb);
		}
		return formatColour(distinctColour(parseColour(wanted).value_or(kDefaultColour), taken));
	}

	void sendPing(Connection& c, std::int64_t now) {
		if (!c.control) return;
		c.lastPingUs = now;
		std::int64_t id = c.nextPingId++;
		c.pings[id] = now;
		while (c.pings.size() > 8) c.pings.erase(c.pings.begin());
		try {
			c.control->send(json{{"t", "ping"}, {"id", id}, {"t1", now}}.dump());
		} catch (std::exception const& e) {
			fail(c, std::string("ping failed: ") + e.what(), kRetryUs);
		}
	}

	void pitch(Connection& c, rtc::binary const& bin, std::int64_t arrivalUs) {
		c.lastHeardUs = std::max(c.lastHeardUs, arrivalUs);
		std::uint32_t firstSeq = 0;
		std::vector<PitchFrame> frames;
		if (!decodePitchPacket(bin.data(), bin.size(), firstSeq, frames)) {
			if (++c.badPackets > kMaxBadPackets) fail(c, "too many malformed pitch packets", kRetryUs);
			return;
		}
		for (std::size_t i = 0; i < frames.size(); ++i) {
			std::uint32_t seq = firstSeq + static_cast<std::uint32_t>(i);
			if (c.haveSeq) {
				auto ahead = static_cast<std::int32_t>(seq - c.lastSeq);
				if (ahead <= 0) continue;  // Already have it (redundant copy) or too old
				if (ahead > 1 && ahead < 1000) c.lost += static_cast<std::uint64_t>(ahead - 1);
			}
			c.haveSeq = true;
			c.lastSeq = seq;
			++c.frames;
			PitchFrame const& f = frames[i];
			// Until the first pong arrives there is no clock offset: place the frame at its arrival time.
			// Nothing is sung after it arrives: a time that says so (clocks a little apart, or a phone that is wrong) is the
			// arrival time too, else a note would seem current for longer than it is.
			bool const timed = c.offsetUs && isPlausibleTime(f.captureUs);
			std::int64_t const hubUs = timed ? std::clamp(f.captureUs - *c.offsetUs, arrivalUs - kHistoryUs, arrivalUs) : arrivalUs;
			if (timed) {
				double age = static_cast<double>(arrivalUs - hubUs) / 1000.0;
				c.ageMs = c.ageMs ? 0.95 * *c.ageMs + 0.05 * age : age;
			}
			c.history.push_back(PitchPoint{hubUs, f.freq, f.stableDb});
		}
		if (!c.history.empty() && c.sendingPitch() && slots[*c.slot].mode != SendMode::Idle) setLatest(*c.slot, c.history.back());
		while (!c.history.empty() && (c.history.size() > kMaxHistory || c.history.front().hubUs < arrivalUs - kHistoryUs)) c.history.pop_front();
	}

	void logStats(Connection& c, std::int64_t now) {
		c.lastStatsUs = now;
		std::ostringstream oss;
		oss.setf(std::ios::fixed);
		oss.precision(1);
		oss << title(c) << " stats: frames " << c.frames << ", lost " << c.lost;
		if (c.rttUs) oss << ", rtt " << static_cast<double>(*c.rttUs) / 1000.0 << " ms";
		if (c.offsetUs) oss << ", clock offset " << static_cast<double>(*c.offsetUs) / 1000.0 << " ms";
		if (c.ageMs) oss << ", frame age " << *c.ageMs << " ms";
		if (c.audioPackets) oss << "; audio packets " << c.audioPackets << ", lost " << c.audioLost << ", ran dry " << audioUnderruns(*c.slot);
		if (c.audioDb && c.sendingAudio()) oss << ", level " << *c.audioDb << " dB";
		std::size_t const dropped = c.backlog->dropped.load();
		if (dropped) oss << "; dropped " << dropped << " (sent faster than the hub could take)";
		if (dropped > c.droppedLogged) {
			log(title(c) + ": the phone sends faster than the hub can take; " + std::to_string(dropped - c.droppedLogged)
			  + " messages dropped", c.droppedLogged ? LogLevel::Detail : LogLevel::Problem);
			c.droppedLogged = dropped;
		}
		log(oss.str());
	}

	void teardown(Connection& c) {
		closeQuietly(c.control);
		closeQuietly(c.pitch);
		closeQuietly(c.audio);
		closeQuietly(c.pc);
		closeQuietly(c.ws);
	}

	/// Ends a connection, frees its slot and schedules the peer's next attempt. retryUs: 0 if the phone did nothing
	/// wrong, and the hub has no slot for it.
	void fail(Connection& c, std::string const& reason, std::int64_t retryUs) {
		auto const keep = find(c.id);  // c must outlive this function
		if (!keep) return;             // Ended already
		bool const connected = c.state == SlotState::Connected;
		auto p = peers.find(c.peerKey);
		// A phone that keeps failing the same way is tried again every few seconds: say so once
		LogLevel level = connected || retryUs == 0 || reason == "phone refused: " + foreign("busy") ? LogLevel::Info : LogLevel::Problem;
		if (p != peers.end() && !connected) {
			if (p->second.lastFailure == reason) level = LogLevel::Detail;
			p->second.lastFailure = reason;
		}
		log(title(c) + ": " + (connected ? "disconnected: " : "failed: ") + reason, level);
		teardown(c);
		left(c);
		flushAudio(c);
		if (c.slot) {
			slots[*c.slot].conn.reset();
			slots[*c.slot].lastError = reason;
			setLatest(*c.slot, std::nullopt);
			setLatestColour(*c.slot, "");
		} else {
			setFreeSlotError(reason);
		}
		if (p != peers.end()) {
			p->second.connection.reset();
			// Nothing that answers as a Net Mike there: wait longer each time. Not for an address the user gave.
			if (c.spoke || retryUs == 0 || p->second.manual) {
				p->second.silentFailures = 0;
			} else if (!p->second.scanned) {
				retryUs = std::min(kRetryUs << std::min(p->second.silentFailures, 5), kSilentRetryMaxUs);
				++p->second.silentFailures;
			}
			p->second.nextAttemptUs = nowUs() + retryUs;
			// A scanned address whose open port did not answer as a Net Mike: something else listens there
			bool const notNetMike = p->second.scanned && !c.spoke && retryUs > 0;
			if (notNetMike) {
				std::string const ep = endpoint(c.host, c.port);
				scanIgnored[ep] = nowUs() + kScanIgnoreUs;
				log("Network scan: " + ep + " did not answer as a Net Mike; not trying it again for " + std::to_string(kScanIgnoreUs / 60'000'000) + " minutes");
			}
			if (!p->second.present || notNetMike) peers.erase(p);
		}
		connections.erase(c.id);
	}

	// ---- Snapshot for the UI ----

	void publish(std::int64_t now) {
		lastSnapshotUs = now;
		HubView v;
		v.slotCount = slotCount;
		v.pairingCode = formatPairingCode(opt.pairingCode);
		v.peersKnown = static_cast<std::size_t>(std::count_if(peers.begin(), peers.end(), [](auto const& p) { return p.second.present; }));
		if (!opt.mdns) v.discovery = "mDNS off";
		else if (browser && browser->available()) v.discovery = "mDNS: browsing for " + std::string(kServiceType);
		else v.discovery = browser ? browser->error() : "mDNS off";
		if (scanRunning) v.discovery += "; fallback network scan running";
		else if (lastScanEndUs) v.discovery += "; fallback network scan found " + std::to_string(lastScanFound) + ", " + std::to_string((now - lastScanEndUs) / 1'000'000) + " s ago";
		// Attempts have no slot yet: the free slots show them, as far as they go
		auto attempt = connections.cbegin();
		for (std::size_t i = 0; i < slotCount; ++i) {
			SlotView s;
			s.index = i;
			Slot const& slot = slots[i];
			s.requested = slot.mode;
			std::shared_ptr<Connection> shown = slot.conn;
			while (!shown && attempt != connections.cend()) {
				if (!attempt->second->slot) shown = attempt->second;
				++attempt;
			}
			if (!shown) {
				s.status = slot.lastError.empty() ? "Waiting for a Net Mike" : "Waiting for a Net Mike (last: " + slot.lastError + ")";
				v.slots.push_back(std::move(s));
				continue;
			}
			Connection const& c = *shown;
			s.state = c.state;
			s.address = endpoint(c.host, c.port);
			switch (c.state) {
			  case SlotState::Connecting: s.status = "Connecting to " + s.address; break;
			  case SlotState::Authenticating: s.status = "Authenticating " + s.address; break;
			  case SlotState::Negotiating: s.status = "Setting up encrypted channel to " + s.address; break;
			  case SlotState::Connected: s.status = "Connected " + s.address; break;
			  case SlotState::Waiting: break;
			}
			s.playerName = c.playerName;
			s.colour = c.colour;
			if (c.rttUs) s.rttMs = static_cast<double>(*c.rttUs) / 1000.0;
			s.ageMs = c.ageMs;
			s.frames = c.frames;
			s.lost = c.lost;
			s.history.assign(c.history.begin(), c.history.end());
			if (!c.history.empty()) s.last = c.history.back();
			s.sending = c.phoneMode;
			s.analyzer = c.phoneAnalyzer;
			s.muted = c.muted;
			s.audioPackets = c.audioPackets;
			s.audioLost = c.audioLost;
			if (c.slot) s.audioUnderruns = audioUnderruns(*c.slot);
			if (c.sendingAudio() && now - c.lastAudioUs < kAudioLevelHoldUs) s.audioDb = c.audioDb;
			v.slots.push_back(std::move(s));
		}
		std::lock_guard<std::mutex> l(viewMutex);
		published = std::move(v);
	}
};

Hub::Hub(HubOptions options): self(std::make_unique<Impl>()) {
	Impl& s = *self;
	s.opt = std::move(options);
	s.slotCount = std::min(s.opt.initialSlots, kMaxSlots);
	s.voices.assign(kMaxSlots, VoiceBuffer(s.opt.audioBufferMs));
	s.log("Net Mike hub starting; accepting " + std::to_string(s.slotCount) + " connection(s)", LogLevel::Info);
	for (auto const& [host, port]: s.opt.manualPeers) s.peerFound(ServiceInfo{"", host, port}, true);
	if (s.opt.mdns) {
		std::weak_ptr<Queue> q = s.queue;
		s.browser = std::make_unique<Browser>(
		  [&s, q](bool added, ServiceInfo const& info) {
			post(q, [&s, added, info] { added ? s.peerFound(info, false) : s.peerLost(info.name); });
		  },
		  [&s, q](std::string const& line) { post(q, [&s, line] { s.log("mDNS: " + sanitiseName(line, 300)); }); });
		if (!s.browser->available()) s.log("mDNS unavailable: " + s.browser->error(), LogLevel::Problem);
	}
	s.publish(nowUs());
	s.worker = std::thread([&s] { s.run(); });
}

Hub::~Hub() {
	self->browser.reset();  // Stop discovery callbacks first
	self->scanCancel = true;  // A running scan stops within ~100 ms; what it posts after the queue closes is dropped
	{
		std::lock_guard<std::mutex> l(self->queue->mutex);
		self->queue->closed = true;
		self->quit = true;
	}
	self->queue->cv.notify_all();
	if (self->worker.joinable()) self->worker.join();
	if (self->scanThread.joinable()) self->scanThread.join();  // Only the worker starts it, so only now is it settled
	self->log("Net Mike hub stopped", LogLevel::Info);
}

void Hub::setSlotCount(std::size_t count) {
	Impl& s = *self;
	s.post([&s, count] { s.setSlotCount(count); });
}

void Hub::setReservedColours(std::vector<std::uint32_t> colours) {
	Impl& s = *self;
	s.post([&s, colours = std::move(colours)]() mutable { s.opt.reservedColours = std::move(colours); });
}

void Hub::scanNow() {
	Impl& s = *self;
	s.post([&s] { s.scanNow(); });
}

void Hub::setMode(std::size_t slot, SendMode mode) {
	Impl& s = *self;
	s.post([&s, slot, mode] { s.setMode(slot, mode); });
}

void Hub::mixAudio(float* out, std::size_t frames) {
	self->mixAudio(out, frames);
}

void Hub::readAudio(std::size_t slot, float* out, std::size_t frames) {
	self->readAudio(slot, out, frames);
}

HubView Hub::view() const {
	std::lock_guard<std::mutex> l(self->viewMutex);
	return self->published;
}

std::optional<PitchPoint> Hub::latestPitch(std::size_t slot) const {
	std::lock_guard<std::mutex> l(self->latestMutex);
	return slot < self->latest.size() ? self->latest[slot] : std::nullopt;
}

std::string Hub::slotColour(std::size_t slot) const {
	std::lock_guard<std::mutex> l(self->latestMutex);
	return slot < self->latestColour.size() ? self->latestColour[slot] : std::string();
}

}  // namespace netmike
