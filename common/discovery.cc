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
#endif

namespace netmike {

#ifdef NETMIKE_HAVE_AVAHI

namespace {
	/// Owns an Avahi client running on its own thread.
	struct AvahiBase {
		AvahiThreadedPoll* poll = nullptr;
		AvahiClient* client = nullptr;
		mutable std::mutex errorMutex;
		std::string errorText;

		void setError(std::string e) { std::lock_guard<std::mutex> l(errorMutex); errorText = std::move(e); }
		std::string error() const { std::lock_guard<std::mutex> l(errorMutex); return errorText; }

		/// Creates the client; clientCb may already run (and must use its own client argument) before this returns.
		void start(AvahiClientCallback clientCb, void* userdata) {
			poll = avahi_threaded_poll_new();
			if (!poll) { setError("cannot create Avahi poll"); return; }
			int err = 0;
			client = avahi_client_new(avahi_threaded_poll_get(poll), AvahiClientFlags(0), clientCb, userdata, &err);
			if (!client) { setError(std::string("Avahi unavailable: ") + avahi_strerror(err)); return; }
			if (avahi_threaded_poll_start(poll) < 0) setError("cannot start Avahi thread");
		}
		void stop() {
			if (poll) avahi_threaded_poll_stop(poll);
			if (client) avahi_client_free(client);  // Also frees browsers and entry groups
			if (poll) avahi_threaded_poll_free(poll);
			poll = nullptr;
			client = nullptr;
		}
	};
}

struct Browser::Impl: AvahiBase {
	static constexpr int kResolveAttempts = 3;
	Callback cb;
	std::function<void(std::string const&)> logFn;
	AvahiServiceBrowser* browser = nullptr;
	// Services browsed but not yet resolved, by (name, interface, protocol): failed resolve attempts so far
	std::map<std::tuple<std::string, int, int>, int> resolving;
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
		auto* self = static_cast<Impl*>(ud);
		if (state == AVAHI_CLIENT_S_RUNNING && !self->browser) {
			self->browser = avahi_service_browser_new(c, AVAHI_IF_UNSPEC, AVAHI_PROTO_UNSPEC, kServiceType, nullptr, AvahiLookupFlags(0), browseCb, self);
			if (!self->browser) self->setError(std::string("mDNS browse failed: ") + avahi_strerror(avahi_client_errno(c)));
		} else if (state == AVAHI_CLIENT_FAILURE) {
			self->setError(std::string("Avahi failure: ") + avahi_strerror(avahi_client_errno(c)));
		}
	}

	static void browseCb(AvahiServiceBrowser* b, AvahiIfIndex iface, AvahiProtocol proto, AvahiBrowserEvent event,
	  char const* name, char const* type, char const* domain, AvahiLookupResultFlags, void* ud) {
		auto* self = static_cast<Impl*>(ud);
		switch (event) {
		  case AVAHI_BROWSER_NEW:
			self->log("\"" + std::string(name) + "\" advertised (interface " + std::to_string(iface) + "), resolving");
			self->resolving[{name, iface, proto}] = 0;
			self->resolve(avahi_service_browser_get_client(b), iface, proto, name, type, domain);
			break;
		  case AVAHI_BROWSER_REMOVE: {
			self->resolving.erase({name, iface, proto});
			auto it = self->seen.find(name);
			if (it == self->seen.end()) break;
			it->second.erase({iface, proto});
			if (it->second.empty()) {
				self->seen.erase(it);
				self->cb(false, ServiceInfo{name, "", 0});
			} else {
				self->report(name);
			}
			break;
		  }
		  case AVAHI_BROWSER_FAILURE:
			self->setError(std::string("mDNS browse failed: ") + avahi_strerror(avahi_client_errno(avahi_service_browser_get_client(b))));
			break;
		  default:
			break;
		}
	}

	static void resolveCb(AvahiServiceResolver* r, AvahiIfIndex iface, AvahiProtocol proto, AvahiResolverEvent event,
	  char const* name, char const* type, char const* domain, char const*, AvahiAddress const* address, std::uint16_t port,
	  AvahiStringList*, AvahiLookupResultFlags, void* ud) {
		auto* self = static_cast<Impl*>(ud);
		auto* c = avahi_service_resolver_get_client(r);
		auto key = std::make_tuple(std::string(name ? name : ""), int(iface), int(proto));
		if (event == AVAHI_RESOLVER_FOUND && address) {
			self->resolving.erase(key);
			char buf[AVAHI_ADDRESS_STR_MAX];
			avahi_address_snprint(buf, sizeof buf, address);
			self->seen[name][{iface, proto}] = ServiceInfo{name, buf, port};
			self->report(name);
		} else if (auto it = self->resolving.find(key); it != self->resolving.end()) {
			// Still advertised (no REMOVE since): a lost reply should not lose the phone for good
			std::string why = avahi_strerror(avahi_client_errno(c));
			if (++it->second < kResolveAttempts) {
				self->log("cannot resolve \"" + std::get<0>(key) + "\" (" + why + "), trying again");
				self->resolve(c, iface, proto, name, type, domain);
			} else {
				self->log("cannot resolve \"" + std::get<0>(key) + "\" (" + why + "), giving up until it is advertised again");
				self->resolving.erase(it);
			}
		}
		avahi_service_resolver_free(r);
	}

	void resolve(AvahiClient* c, AvahiIfIndex iface, AvahiProtocol proto, char const* name, char const* type,
	  char const* domain) {
		// IPv4 addresses only: IPv6 link-local would need a zone index in the WebSocket URL
		if (!avahi_service_resolver_new(c, iface, proto, name, type, domain, AVAHI_PROTO_INET, AvahiLookupFlags(0), resolveCb, this))
			log("cannot resolve \"" + std::string(name) + "\": " + avahi_strerror(avahi_client_errno(c)));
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
		auto* self = static_cast<Impl*>(ud);
		if (state == AVAHI_CLIENT_S_RUNNING) self->publish(c);
		else if ((state == AVAHI_CLIENT_S_COLLISION || state == AVAHI_CLIENT_S_REGISTERING) && self->group) avahi_entry_group_reset(self->group);
		else if (state == AVAHI_CLIENT_FAILURE) self->setError(std::string("Avahi failure: ") + avahi_strerror(avahi_client_errno(c)));
	}
	static void groupCb(AvahiEntryGroup* g, AvahiEntryGroupState state, void* ud) {
		auto* self = static_cast<Impl*>(ud);
		self->group = g;
		if (state == AVAHI_ENTRY_GROUP_COLLISION) self->rename(avahi_entry_group_get_client(g));
		else if (state == AVAHI_ENTRY_GROUP_FAILURE) self->setError("mDNS publish failed");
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

#else  // No mDNS implementation on this platform yet

struct Browser::Impl { std::string error = "mDNS discovery is not implemented on this platform yet; use --peer"; };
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
