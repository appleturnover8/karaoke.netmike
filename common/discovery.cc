// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#include "discovery.hh"

#include "protocol.hh"

#include <map>
#include <mutex>
#include <tuple>
#include <utility>

#ifdef NETMIKE_HAVE_AVAHI
#include <avahi-client/client.h>
#include <avahi-client/lookup.h>
#include <avahi-client/publish.h>
#include <avahi-common/alternative.h>
#include <avahi-common/error.h>
#include <avahi-common/malloc.h>
#include <avahi-common/thread-watch.h>
#include <avahi-common/timeval.h>
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#include <windns.h>
#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32  // Missing from older headers
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cwchar>
#include <set>
#include <thread>
#include <vector>
#endif

namespace netmike {

#ifdef NETMIKE_HAVE_AVAHI

namespace {
	/// Owns an Avahi client running on its own thread. A client that has failed (the daemon stopped or restarted) is of
	/// no more use, so another takes its place kRetryMs later, and waits for the daemon if it is not back yet.
	struct AvahiBase {
		static constexpr unsigned kRetryMs = 1000;
		AvahiThreadedPoll* poll = nullptr;
		AvahiClient* client = nullptr;
		AvahiTimeout* retry = nullptr;
		AvahiClientCallback clientCallback = nullptr;
		void* clientUserdata = nullptr;
		mutable std::mutex errorMutex;
		std::string errorText;

		void setError(std::string e) { std::lock_guard<std::mutex> l(errorMutex); errorText = std::move(e); }
		std::string error() const { std::lock_guard<std::mutex> l(errorMutex); return errorText; }

		/// Creates the client; cb may already run (and must use its own client argument) before this returns.
		void start(AvahiClientCallback cb, void* userdata) {
			clientCallback = cb;
			clientUserdata = userdata;
			poll = avahi_threaded_poll_new();
			if (!poll) { setError("cannot create Avahi poll"); return; }
			connect();
			if (avahi_threaded_poll_start(poll) < 0) setError("cannot start Avahi thread");
		}
		void stop() {
			if (poll) avahi_threaded_poll_stop(poll);
			if (retry) avahi_threaded_poll_get(poll)->timeout_free(retry);
			if (client) avahi_client_free(client);  // Also frees browsers, resolvers and entry groups
			if (poll) avahi_threaded_poll_free(poll);
			poll = nullptr;
			client = nullptr;
			retry = nullptr;
		}
		/// For the client callback to call first, in every state.
		void stateChanged(AvahiClient* c, AvahiClientState state) {
			if (state == AVAHI_CLIENT_CONNECTING) {
				setError("the Avahi daemon is not running");
			} else if (state == AVAHI_CLIENT_FAILURE) {
				setError(std::string("Avahi failure: ") + avahi_strerror(avahi_client_errno(c)));
				retryLater();
			}
		}

	  private:
		void connect() {
			int err = 0;
			client = avahi_client_new(avahi_threaded_poll_get(poll), AVAHI_CLIENT_NO_FAIL, clientCallback, clientUserdata, &err);
			if (client) return;
			setError(std::string("Avahi unavailable: ") + avahi_strerror(err));
			retryLater();
		}
		void retryLater() {
			if (retry) return;
			AvahiPoll const& api = *avahi_threaded_poll_get(poll);
			timeval at{};
			avahi_elapse_time(&at, kRetryMs, 0);
			retry = api.timeout_new(&api, &at, retryCb, this);
		}
		static void retryCb(AvahiTimeout* timeout, void* ud) {
			auto& self = *static_cast<AvahiBase*>(ud);
			avahi_threaded_poll_get(self.poll)->timeout_free(timeout);
			self.retry = nullptr;
			if (self.client) avahi_client_free(std::exchange(self.client, nullptr));
			self.connect();
		}
	};
}

struct Browser::Impl: AvahiBase {
	static constexpr int kResolveAttempts = 3;
	Callback cb;
	std::function<void(std::string const&)> logFn;
	AvahiServiceBrowser* browser = nullptr;
	/// Kept for as long as the service is advertised: it reports the address again whenever that changes
	struct Resolver {
		AvahiServiceResolver* avahi = nullptr;
		int failures = 0;  // In a row
	};
	std::map<std::tuple<std::string, int, int>, Resolver> resolvers;  // By (name, interface, protocol)
	// Instance name -> (interface, protocol) -> resolved address. A service shows up once per interface.
	std::map<std::string, std::map<std::pair<int, int>, ServiceInfo>> seen;

	void report(std::string const& name) {
		auto it = seen.find(name);
		if (it == seen.end()) return;
		// Prefer a LAN address over loopback (both appear when the phone side runs on this machine)
		ServiceInfo const* best = nullptr;
		for (auto const& [key, info]: it->second) {
			if (!best || best->host.rfind("127.", 0) == 0) best = &info;
		}
		if (best) cb(true, *best);
	}

	static void clientCb(AvahiClient* c, AvahiClientState state, void* ud) {
		auto& self = *static_cast<Impl*>(ud);
		self.stateChanged(c, state);
		if (state == AVAHI_CLIENT_FAILURE) {
			self.log(self.error() + "; browsing again once the daemon is back");
			self.forgetAll();
		} else if (state == AVAHI_CLIENT_S_RUNNING && !self.browser) {
			self.browser = avahi_service_browser_new(c, AVAHI_IF_UNSPEC, AVAHI_PROTO_UNSPEC, kServiceType, nullptr, AvahiLookupFlags(0), browseCb, &self);
			self.setError(self.browser ? "" : std::string("mDNS browse failed: ") + avahi_strerror(avahi_client_errno(c)));
		}
	}

	/// The client has failed: whatever was found is unknown again. Its browser and resolvers are freed with it.
	void forgetAll() {
		browser = nullptr;
		resolvers.clear();
		auto const gone = std::exchange(seen, {});
		for (auto const& [name, addresses]: gone) cb(false, ServiceInfo{name, "", 0});
	}

	static void browseCb(AvahiServiceBrowser* b, AvahiIfIndex iface, AvahiProtocol proto, AvahiBrowserEvent event,
	  char const* name, char const* type, char const* domain, AvahiLookupResultFlags, void* ud) {
		auto& self = *static_cast<Impl*>(ud);
		switch (event) {
		  case AVAHI_BROWSER_NEW:
			self.log("\"" + std::string(name) + "\" advertised (interface " + std::to_string(iface) + "), resolving");
			self.stopResolver({name, iface, proto});
			self.resolve(avahi_service_browser_get_client(b), iface, proto, name, type, domain);
			break;
		  case AVAHI_BROWSER_REMOVE: {
			self.stopResolver({name, iface, proto});
			auto it = self.seen.find(name);
			if (it == self.seen.end()) break;
			it->second.erase({iface, proto});
			if (it->second.empty()) {
				self.seen.erase(it);
				self.cb(false, ServiceInfo{name, "", 0});
			} else {
				self.report(name);
			}
			break;
		  }
		  case AVAHI_BROWSER_FAILURE:
			self.setError(std::string("mDNS browse failed: ") + avahi_strerror(avahi_client_errno(avahi_service_browser_get_client(b))));
			break;
		  default:
			break;
		}
	}

	static void resolveCb(AvahiServiceResolver* r, AvahiIfIndex iface, AvahiProtocol proto, AvahiResolverEvent event,
	  char const* name, char const* type, char const* domain, char const*, AvahiAddress const* address, std::uint16_t port,
	  AvahiStringList*, AvahiLookupResultFlags, void* ud) {
		auto& self = *static_cast<Impl*>(ud);
		auto* c = avahi_service_resolver_get_client(r);
		auto const key = std::make_tuple(std::string(name ? name : ""), static_cast<int>(iface), static_cast<int>(proto));
		auto it = self.resolvers.find(key);
		if (it == self.resolvers.end()) return;
		if (event == AVAHI_RESOLVER_FOUND && address) {
			it->second.failures = 0;
			char buf[AVAHI_ADDRESS_STR_MAX];
			avahi_address_snprint(buf, sizeof buf, address);
			self.seen[name][{iface, proto}] = ServiceInfo{name, buf, port};
			self.report(name);
			return;
		}
		// Still advertised (no REMOVE since): a lost reply should not lose the phone for good
		std::string const why = avahi_strerror(avahi_client_errno(c));
		bool const again = ++it->second.failures < kResolveAttempts;
		self.log("cannot resolve \"" + std::get<0>(key) + "\" (" + why + "), " + (again ? "trying again" : "giving up until it is advertised again"));
		avahi_service_resolver_free(std::exchange(it->second.avahi, nullptr));
		if (again) self.resolve(c, iface, proto, name, type, domain);
		else self.resolvers.erase(it);
	}

	/// Starts resolving a service; a resolver of it that is there already keeps its count of failures.
	void resolve(AvahiClient* c, AvahiIfIndex iface, AvahiProtocol proto, char const* name, char const* type,
	  char const* domain) {
		auto const key = std::make_tuple(std::string(name), static_cast<int>(iface), static_cast<int>(proto));
		// IPv4 addresses only: IPv6 link-local would need a zone index in the WebSocket URL
		auto* r = avahi_service_resolver_new(c, iface, proto, name, type, domain, AVAHI_PROTO_INET, AvahiLookupFlags(0), resolveCb, this);
		if (r) {
			resolvers[key].avahi = r;
		} else {
			log("cannot resolve \"" + std::string(name) + "\": " + avahi_strerror(avahi_client_errno(c)));
			resolvers.erase(key);
		}
	}

	void stopResolver(std::tuple<std::string, int, int> const& key) {
		auto it = resolvers.find(key);
		if (it == resolvers.end()) return;
		avahi_service_resolver_free(it->second.avahi);
		resolvers.erase(it);
	}

	void log(std::string const& line) { if (logFn) logFn(line); }
};

Browser::Browser(Callback cb, std::function<void(std::string const&)> log): self(std::make_unique<Impl>()) {
	self->cb = std::move(cb);
	self->logFn = std::move(log);
	self->start(Impl::clientCb, self.get());
}
Browser::~Browser() { self->stop(); }
bool Browser::available() const { return self->error().empty(); }
std::string Browser::error() const { return self->error(); }

struct Publisher::Impl: AvahiBase {
	std::string name;
	std::uint16_t port = 0;
	AvahiEntryGroup* group = nullptr;

	void publish(AvahiClient* c) {
		if (!group) group = avahi_entry_group_new(c, groupCb, this);
		if (!group) { setError(std::string("mDNS publish failed: ") + avahi_strerror(avahi_client_errno(c))); return; }
		if (!avahi_entry_group_is_empty(group)) return;
		int r = avahi_entry_group_add_service(group, AVAHI_IF_UNSPEC, AVAHI_PROTO_UNSPEC, AvahiPublishFlags(0),
		  name.c_str(), kServiceType, nullptr, nullptr, port, "netmike=1", nullptr);
		if (r == AVAHI_ERR_COLLISION) { rename(c); return; }
		if (r < 0 || avahi_entry_group_commit(group) < 0) setError(std::string("mDNS publish failed: ") + avahi_strerror(r));
	}
	void rename(AvahiClient* c) {
		char* alt = avahi_alternative_service_name(name.c_str());
		name = alt;
		avahi_free(alt);
		avahi_entry_group_reset(group);
		publish(c);
	}

	static void clientCb(AvahiClient* c, AvahiClientState state, void* ud) {
		auto& self = *static_cast<Impl*>(ud);
		self.stateChanged(c, state);
		if (state == AVAHI_CLIENT_FAILURE) self.group = nullptr;  // It is freed with the client
		else if (state == AVAHI_CLIENT_S_RUNNING) { self.setError(""); self.publish(c); }
		else if ((state == AVAHI_CLIENT_S_COLLISION || state == AVAHI_CLIENT_S_REGISTERING) && self.group) avahi_entry_group_reset(self.group);
	}
	static void groupCb(AvahiEntryGroup* g, AvahiEntryGroupState state, void* ud) {
		auto& self = *static_cast<Impl*>(ud);
		self.group = g;
		if (state == AVAHI_ENTRY_GROUP_COLLISION) self.rename(avahi_entry_group_get_client(g));
		else if (state == AVAHI_ENTRY_GROUP_FAILURE) self.setError("mDNS publish failed");
	}
};

Publisher::Publisher(std::string name, std::uint16_t port): self(std::make_unique<Impl>()) {
	self->name = std::move(name);
	self->port = port;
	self->start(Impl::clientCb, self.get());
}
Publisher::~Publisher() { self->stop(); }
bool Publisher::available() const { return self->error().empty(); }
std::string Publisher::error() const { return self->error(); }

#elif defined(_WIN32)

// ---- Windows: the system's own DNS-SD ----
//
// NOT TESTED: written and compiled on Linux, not yet run on Windows. Things to check first on a real Windows PC are
// marked "Check on Windows" below; the log (testhub.log) shows each step, so a failure should be easy to place.
//
// Uses DnsServiceBrowse and DnsServiceResolve from dnsapi.dll, which Windows 10 version 1809 (October 2018) and
// later have. They go through the system's DNS Client service, which already has its firewall allowance for mDNS,
// so the game needs no firewall rule (as with Avahi on Linux). The functions are loaded at run time: on older
// Windows the program still starts, discovery reports itself unavailable, and the hub's fallback scan takes over.
// Only browsing (the game's side) is done; advertising (the phone's side) is not, as no phone runs on Windows.
//
// Windows' browse reports services as they answer but is not documented to report them going away, so this
// restarts the browse every kCycleUs (each start asks the network afresh) and forgets a phone not heard from for
// kExpireUs. A phone that sends an mDNS goodbye (record TTL 0) is forgotten at once.

namespace {
	// The DNS-SD declarations from windns.h, repeated here: older Windows SDKs and MinGW's headers lack them. They
	// are the documented layouts (learn.microsoft.com, windns.h, "DNS_SERVICE_*").
	constexpr ULONG kDnsQueryRequestVersion1 = 1;
	constexpr DNS_STATUS kDnsRequestPending = 9506;
	struct DnsServiceInstance {
		LPWSTR pszInstanceName;
		LPWSTR pszHostName;
		DWORD* ip4Address;  // IP4_ADDRESS: network byte order
		void* ip6Address;
		WORD wPort;  // Check on Windows: host byte order, as Microsoft's samples print it (the log shows the port)
		WORD wPriority;
		WORD wWeight;
		DWORD dwPropertyCount;
		PWSTR* keys;
		PWSTR* values;
		DWORD dwInterfaceIndex;
	};
	using BrowseCallback = VOID (WINAPI*)(DWORD status, PVOID context, DNS_RECORDW* records);
	using ResolveCallback = VOID (WINAPI*)(DWORD status, PVOID context, DnsServiceInstance* instance);
	struct DnsServiceBrowseRequest { ULONG Version; ULONG InterfaceIndex; PCWSTR QueryName; BrowseCallback callback; PVOID context; };
	struct DnsServiceResolveRequest { ULONG Version; ULONG InterfaceIndex; PWSTR QueryName; ResolveCallback callback; PVOID context; };
	struct DnsServiceCancel { PVOID reserved; };

	struct DnsSdApi {
		DNS_STATUS (WINAPI* browse)(DnsServiceBrowseRequest*, DnsServiceCancel*) = nullptr;
		DNS_STATUS (WINAPI* browseCancel)(DnsServiceCancel*) = nullptr;
		DNS_STATUS (WINAPI* resolve)(DnsServiceResolveRequest*, DnsServiceCancel*) = nullptr;
		VOID (WINAPI* freeInstance)(DnsServiceInstance*) = nullptr;
		VOID (WINAPI* freeRecords)(PVOID, DNS_FREE_TYPE) = nullptr;  // DnsFree: what DnsRecordListFree expands to
		bool ok() const { return browse && browseCancel && resolve && freeInstance && freeRecords; }
	};

	template <typename F> void load(HMODULE m, F& f, char const* name) {
		f = reinterpret_cast<F>(reinterpret_cast<void*>(::GetProcAddress(m, name)));
	}

	DnsSdApi const& dnsSd() {
		static DnsSdApi const api = [] {
			DnsSdApi a;
			// From System32 only. Never freed: a callback may still be on its way when a Browser goes.
			HMODULE m = ::LoadLibraryExW(L"dnsapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
			if (!m) return a;
			load(m, a.browse, "DnsServiceBrowse");
			load(m, a.browseCancel, "DnsServiceBrowseCancel");
			load(m, a.resolve, "DnsServiceResolve");
			load(m, a.freeInstance, "DnsServiceFreeInstance");
			load(m, a.freeRecords, "DnsFree");
			return a;
		}();
		return api;
	}

	std::string toUtf8(std::wstring const& w) {
		if (w.empty()) return {};
		int n = ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
		std::string out(static_cast<std::size_t>(std::max(n, 0)), '\0');
		if (n > 0) ::WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
		return out;
	}

	std::wstring const kQueryName = L"_netmike._tcp.local";  // kServiceType in the .local domain
	std::wstring const kSuffix = L"." + kQueryName;

	bool endsWithNoCase(std::wstring const& s, std::wstring const& suffix) {
		return s.size() >= suffix.size() && ::_wcsicmp(s.c_str() + (s.size() - suffix.size()), suffix.c_str()) == 0;
	}
}

struct Browser::Impl {
	static constexpr std::int64_t kCycleUs = 15'000'000;
	static constexpr std::int64_t kExpireUs = 50'000'000;      // Three cycles missed, and a little
	static constexpr std::int64_t kResolveGiveUpUs = 10'000'000;  // Then the next sighting tries again

	struct Entry {
		ServiceInfo info;
		std::int64_t lastSeenUs = 0, resolveStartedUs = 0;
		bool reported = false, resolving = false;
	};
	struct Event { bool added; ServiceInfo info; };
	struct State {
		std::mutex mutex;
		Callback cb;
		std::function<void(std::string const&)> logFn;
		std::map<std::wstring, Entry> entries;  // By full instance name, "Name._netmike._tcp.local"
		bool stopping = false;
		std::string error;

		void log(std::string const& line) { if (logFn) logFn(line); }
		/// Runs the callbacks for events gathered under the lock, after it is released
		void emit(std::vector<Event> const& events) { for (Event const& e: events) cb(e.added, e.info); }
		std::map<std::wstring, Entry>::iterator find(std::wstring const& name) {
			auto it = entries.find(name);
			if (it != entries.end()) return it;
			for (it = entries.begin(); it != entries.end(); ++it) if (::_wcsicmp(it->first.c_str(), name.c_str()) == 0) return it;
			return it;
		}
	};
	/// The context the system's callbacks get. Deliberately never freed (one small object per Browser): a callback
	/// can arrive after the Browser has gone, and then finds the state expired and does nothing. Also keeps the
	/// names that resolve requests point to.
	struct Anchor {
		std::weak_ptr<State> state;
		std::mutex namesMutex;
		std::set<std::wstring> names;
	};

	std::shared_ptr<State> state = std::make_shared<State>();
	Anchor* anchor = new Anchor;
	DnsServiceCancel browseCancel{};
	bool browsing = false;
	std::thread refresher;
	std::mutex stopMutex;
	std::condition_variable stopCv;
	bool stop = false;

	void setError(std::string e) {
		std::lock_guard<std::mutex> l(state->mutex);
		state->error = std::move(e);
	}

	void startBrowse() {
		browseCancel = DnsServiceCancel{};
		DnsServiceBrowseRequest req{kDnsQueryRequestVersion1, 0, kQueryName.c_str(), &browseCb, anchor};
		DNS_STATUS const s = dnsSd().browse(&req, &browseCancel);
		browsing = s == kDnsRequestPending;
		if (browsing) setError("");
		else setError("mDNS browse failed (DnsServiceBrowse error " + std::to_string(s) + ")");
	}

	void refresh() {
		for (;;) {
			{
				std::unique_lock<std::mutex> l(stopMutex);
				stopCv.wait_for(l, std::chrono::microseconds(kCycleUs), [this] { return stop; });
			}
			if (browsing) dnsSd().browseCancel(&browseCancel);
			browsing = false;
			std::vector<Event> events;
			{
				std::lock_guard<std::mutex> l(state->mutex);
				if (state->stopping) return;
				std::int64_t const now = nowUs();
				for (auto it = state->entries.begin(); it != state->entries.end();) {
					Entry& e = it->second;
					if (e.resolving && now - e.resolveStartedUs > kResolveGiveUpUs) e.resolving = false;
					if (now - e.lastSeenUs > kExpireUs) {
						state->log("\"" + e.info.name + "\" not heard from for " + std::to_string(kExpireUs / 1'000'000) + " s: gone");
						if (e.reported) events.push_back({false, e.info});
						it = state->entries.erase(it);
					} else {
						++it;
					}
				}
			}
			state->emit(events);
			startBrowse();
		}
	}

	static void startResolve(Anchor& anchor, std::shared_ptr<State> const& st, std::wstring const& name) {
		std::wstring const& stable = [&]() -> std::wstring const& {
			std::lock_guard<std::mutex> l(anchor.namesMutex);
			return *anchor.names.insert(name).first;  // std::set nodes stay put
		}();
		DnsServiceCancel cancel{};
		DnsServiceResolveRequest req{kDnsQueryRequestVersion1, 0, const_cast<PWSTR>(stable.c_str()), &resolveCb, &anchor};
		DNS_STATUS const s = dnsSd().resolve(&req, &cancel);
		if (s == kDnsRequestPending) return;
		std::lock_guard<std::mutex> l(st->mutex);
		st->log("cannot resolve \"" + toUtf8(name) + "\" (DnsServiceResolve error " + std::to_string(s) + "), trying again when next seen");
		if (auto it = st->find(name); it != st->entries.end()) it->second.resolving = false;
	}

	static VOID WINAPI browseCb(DWORD status, PVOID context, DNS_RECORDW* records) {
		auto& anchor = *static_cast<Anchor*>(context);
		std::shared_ptr<State> st = anchor.state.lock();
		std::vector<Event> events;
		std::vector<std::wstring> toResolve;
		if (st) {
			std::lock_guard<std::mutex> l(st->mutex);
			if (status != ERROR_SUCCESS && status != ERROR_CANCELLED && !st->stopping)
				st->log("browse callback reported error " + std::to_string(status));
			std::int64_t const now = nowUs();
			for (DNS_RECORDW* r = records; r && status == ERROR_SUCCESS && !st->stopping; r = r->pNext) {
				if (r->wType != DNS_TYPE_PTR || !r->Data.PTR.pNameHost) continue;
				std::wstring const full = r->Data.PTR.pNameHost;
				if (!endsWithNoCase(full, kSuffix)) continue;
				auto it = st->find(full);
				if (r->dwTtl == 0) {  // Goodbye
					if (it == st->entries.end()) continue;
					st->log("\"" + it->second.info.name + "\" said goodbye");
					if (it->second.reported) events.push_back({false, it->second.info});
					st->entries.erase(it);
					continue;
				}
				Entry& e = it != st->entries.end() ? it->second : st->entries[full];
				e.lastSeenUs = now;
				e.info.name = toUtf8(full.substr(0, full.size() - kSuffix.size()));
				if (!e.reported && !e.resolving) {
					e.resolving = true;
					e.resolveStartedUs = now;
					st->log("\"" + e.info.name + "\" advertised, resolving");
					toResolve.push_back(full);
				}
			}
		}
		if (records) dnsSd().freeRecords(records, DnsFreeRecordList);
		if (!st) return;
		for (std::wstring const& name: toResolve) startResolve(anchor, st, name);
		st->emit(events);
	}

	static VOID WINAPI resolveCb(DWORD status, PVOID context, DnsServiceInstance* instance) {
		auto& anchor = *static_cast<Anchor*>(context);
		std::shared_ptr<State> st = anchor.state.lock();
		std::vector<Event> events;
		if (st) {
			std::lock_guard<std::mutex> l(st->mutex);
			if (status != ERROR_SUCCESS || !instance || !instance->pszInstanceName) {
				// The request's name is not given back on failure: kResolveGiveUpUs lets the next sighting retry
				if (!st->stopping) st->log("a resolve failed (error " + std::to_string(status) + "), trying again when next seen");
			} else if (auto it = st->find(instance->pszInstanceName); it != st->entries.end() && !st->stopping) {
				Entry& e = it->second;
				e.resolving = false;
				if (!instance->ip4Address) {
					// IPv4 only: IPv6 link-local would need a zone index in the WebSocket URL
					st->log("\"" + e.info.name + "\" has no IPv4 address");
				} else {
					DWORD const a = *instance->ip4Address;  // Network byte order: the first octet is the lowest byte
					std::string const host = std::to_string(a & 0xFF) + "." + std::to_string(a >> 8 & 0xFF) + "." + std::to_string(a >> 16 & 0xFF) + "." + std::to_string(a >> 24 & 0xFF);
					bool const changed = !e.reported || e.info.host != host || e.info.port != instance->wPort;
					e.info.host = host;
					e.info.port = instance->wPort;
					e.reported = true;
					st->log("\"" + e.info.name + "\" resolved to " + host + ":" + std::to_string(e.info.port));
					if (changed) events.push_back({true, e.info});
				}
			}
		}
		if (instance) dnsSd().freeInstance(instance);
		if (st) st->emit(events);
	}
};

Browser::Browser(Callback cb, std::function<void(std::string const&)> log): self(std::make_unique<Impl>()) {
	self->state->cb = std::move(cb);
	self->state->logFn = std::move(log);
	self->anchor->state = self->state;
	if (!dnsSd().ok()) {
		self->setError("mDNS discovery needs Windows 10 version 1809 or later (DnsServiceBrowse not found)");
		return;
	}
	self->startBrowse();
	self->refresher = std::thread([&impl = *self] { impl.refresh(); });
}
Browser::~Browser() {
	{
		std::lock_guard<std::mutex> l(self->state->mutex);
		self->state->stopping = true;
	}
	{
		std::lock_guard<std::mutex> l(self->stopMutex);
		self->stop = true;
	}
	self->stopCv.notify_all();
	if (self->refresher.joinable()) self->refresher.join();  // It cancels the browse on its way out
	// The Anchor stays (see there): callbacks still on their way find the state gone
}
bool Browser::available() const { std::lock_guard<std::mutex> l(self->state->mutex); return self->state->error.empty(); }
std::string Browser::error() const { std::lock_guard<std::mutex> l(self->state->mutex); return self->state->error; }

struct Publisher::Impl { std::string error = "mDNS advertising is not implemented on Windows (only browsing, for the hub)"; };
Publisher::Publisher(std::string, std::uint16_t): self(std::make_unique<Impl>()) {}
Publisher::~Publisher() = default;
bool Publisher::available() const { return false; }
std::string Publisher::error() const { return self->error; }

#else  // No mDNS implementation on this platform yet

struct Browser::Impl { std::string error = "mDNS discovery is not implemented on this platform yet (the hub falls back to scanning the network)"; };
Browser::Browser(Callback, std::function<void(std::string const&)>): self(std::make_unique<Impl>()) {}
Browser::~Browser() = default;
bool Browser::available() const { return false; }
std::string Browser::error() const { return self->error; }

struct Publisher::Impl { std::string error = "mDNS advertising is not implemented on this platform yet"; };
Publisher::Publisher(std::string, std::uint16_t): self(std::make_unique<Impl>()) {}
Publisher::~Publisher() = default;
bool Publisher::available() const { return false; }
std::string Publisher::error() const { return self->error; }

#endif

}  // namespace netmike
