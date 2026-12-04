// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#pragma once

// mDNS / DNS-SD through the operating system's own responder. Using the system service matters: it already has a
// firewall allowance, whereas a responder inside Performous would need an inbound rule.
//   Linux:   Avahi, browsing and advertising.
//   Windows: the system's DNS-SD (DnsServiceBrowse, Windows 10 version 1809 or later), browsing only. NOT TESTED yet.
//   macOS:   not done yet (dns_sd).
// Where mDNS is missing or the network blocks it, the hub falls back to scanning the network (hub/network_scan.hh).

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
