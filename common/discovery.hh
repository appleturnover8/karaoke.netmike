#pragma once

// mDNS / DNS-SD through the operating system's own responder (Avahi on Linux). Using the system service matters:
// it already has a firewall allowance, whereas a responder inside Performous would need an inbound rule.
// Windows (DnsServiceBrowse) and macOS (dns_sd) are not implemented in this proof of concept.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace netmike {

struct ServiceInfo {
	std::string name;  ///< mDNS instance name, unique on the network
	std::string host;  ///< Numeric IPv4 address
	std::uint16_t port = 0;
};

/// Browses for Net Mike services. Callbacks arrive on a discovery thread.
class Browser {
  public:
	/// added = true: a service appeared or its address changed. added = false: it has gone from every interface.
	using Callback = std::function<void(bool added, ServiceInfo const& info)>;
	/// [log] gets what happens between a service being seen and being reported (resolving it, and failures), for
	/// finding out why a phone that advertises is not found. Also on the discovery thread.
	explicit Browser(Callback cb, std::function<void(std::string const&)> log = {});
	~Browser();
	bool available() const;
	std::string error() const;
  private:
	struct Impl;
	std::unique_ptr<Impl> self;
};

/// Advertises a Net Mike service (used by the phone side).
class Publisher {
  public:
	Publisher(std::string name, std::uint16_t port);
	~Publisher();
	bool available() const;
	std::string error() const;
  private:
	struct Impl;
	std::unique_ptr<Impl> self;
};

}  // namespace netmike
