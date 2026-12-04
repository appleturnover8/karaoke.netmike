// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#pragma once

// FALLBACK ONLY: finding phones by trying the Net Mike port on every address of the local network.
//
// Scanning a network is not what good software does. It sends a connection attempt to every device on the network,
// most of which have nothing to do with Net Mike, and network monitoring tools may flag it. Net Mike's way of
// finding phones is mDNS (discovery.hh), where each phone announces itself and nobody is probed. This scan exists
// only because mDNS does not always get through: some routers, mesh systems and guest networks drop the multicast
// it uses, and some platforms have no mDNS implementation here yet (and on Windows before 10 version 1809 none in
// the system). Without it, the only way left is for the user to type in the phone's address, which nobody can be
// expected to find out.
//
// What it does, and what it does not do:
//   - It only opens TCP connections to kDefaultPort (47300) and closes them again at once: no data is sent, nothing
//     else is probed, no other port, no ICMP, no ARP of its own. A phone treats such a connection as nothing at all
//     (it only starts a session once a WebSocket opens).
//   - It only looks at the networks this computer is on: IPv4 interfaces that are up, not loopback, with a private
//     address (10/8, 172.16/12, 192.168/16). Link-local (169.254/16) and anything public are never scanned. Of a
//     network larger than /24 only the /24 around this computer's own address is scanned. At most kMaxAddresses in
//     all.
//   - It is gentle: kBatch connection attempts at a time, each given kTimeoutMs to answer.
//   - An open port is only a candidate. The hub then makes its normal, authenticated connection to it; anything
//     that does not answer as a Net Mike is dropped, and the hub does not try that address again for a while.
//   - It runs only when the hub decides mDNS has not done the job (see HubOptions::scanFallback for when), and it
//     logs every run: why, which networks, how many addresses, and what it found.
//   - A phone that could not have kDefaultPort (another app had it) listens on another port, which the scan cannot
//     find. mDNS still finds it.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace netmike {

/// One network the scan covers.
struct ScanNetwork {
	std::string interfaceName;  ///< As the system names it ("wlan0", "Wi-Fi")
	std::string address;        ///< This computer's address on it, dotted
	std::string range;          ///< What is scanned, "192.168.1.0/24"
	std::vector<std::uint32_t> hosts;  ///< Addresses to try, host byte order (this computer's own included)
};

/// The networks a scan would cover, by the rules above. [log] hears about the interfaces left out, and why.
std::vector<ScanNetwork> scanNetworks(std::function<void(std::string const&)> const& log);

struct ScanResult {
	std::vector<std::string> open;   ///< Addresses (dotted) where kDefaultPort accepted a connection
	std::size_t probed = 0;          ///< Addresses tried
	std::int64_t elapsedUs = 0;
	std::string error;               ///< Why it could not scan at all, or empty
};

/// Runs one scan: blocks for a few seconds (about kTimeoutMs per kBatch addresses). Stops early, with what it has,
/// once [cancel] is set. [log] gets the networks covered. Call from a thread of its own.
ScanResult scanForPhones(std::uint16_t port, std::atomic<bool> const& cancel, std::function<void(std::string const&)> const& log);

namespace scan {
	constexpr std::size_t kMaxAddresses = 1024;  ///< Four /24 networks
	constexpr std::size_t kBatch = 64;           ///< Connection attempts open at once
	constexpr int kTimeoutMs = 1000;             ///< A phone in Wi-Fi power saving can take a few hundred ms to answer
}

}  // namespace netmike
