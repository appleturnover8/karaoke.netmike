// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
// FALLBACK ONLY: see network_scan.hh for why this exists and what it does and does not do.

#include "network_scan.hh"

#include "protocol.hh"

#ifdef _WIN32
// WSAPoll and the interfaces' prefix lengths need Windows Vista or later; older MinGW headers hide them otherwise
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0600
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cerrno>
#endif

#include <algorithm>
#include <set>
#include <utility>

namespace netmike {

namespace {
#ifdef _WIN32
	using Socket = SOCKET;
	constexpr Socket kNoSocket = INVALID_SOCKET;
	void closeSocket(Socket s) { ::closesocket(s); }
	int pollSockets(WSAPOLLFD* fds, std::size_t n, int timeoutMs) { return ::WSAPoll(fds, static_cast<ULONG>(n), timeoutMs); }
	using PollFd = WSAPOLLFD;
	/// Winsock is started for as long as one of these lives (WSAStartup counts, so this is safe beside other users)
	struct Winsock {
		bool ok;
		Winsock() { WSADATA d; ok = ::WSAStartup(MAKEWORD(2, 2), &d) == 0; }
		~Winsock() { if (ok) ::WSACleanup(); }
	};
#else
	using Socket = int;
	constexpr Socket kNoSocket = -1;
	void closeSocket(Socket s) { ::close(s); }
	int pollSockets(pollfd* fds, std::size_t n, int timeoutMs) { return ::poll(fds, static_cast<nfds_t>(n), timeoutMs); }
	using PollFd = pollfd;
	struct Winsock { bool ok = true; };
#endif

	std::string dotted(std::uint32_t a) {
		return std::to_string(a >> 24) + "." + std::to_string(a >> 16 & 0xFF) + "." + std::to_string(a >> 8 & 0xFF) + "." + std::to_string(a & 0xFF);
	}

	/// 10/8, 172.16/12, 192.168/16: the only networks scanned
	bool isPrivate(std::uint32_t a) {
		return (a >> 24) == 10 || (a >> 20) == (172u << 4 | 1) || (a >> 16) == (192u << 8 | 168);
	}

	/// An interface's IPv4 address and prefix length, host byte order
	struct Interface { std::string name; std::uint32_t address; int prefix; };

	std::vector<Interface> interfaces(std::function<void(std::string const&)> const& log) {
		std::vector<Interface> out;
#ifdef _WIN32
		ULONG size = 16 * 1024;
		std::vector<unsigned char> buf;
		ULONG r = ERROR_BUFFER_OVERFLOW;
		for (int attempt = 0; attempt < 3 && r == ERROR_BUFFER_OVERFLOW; ++attempt) {
			buf.resize(size);
			r = ::GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
			  nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &size);
		}
		if (r != NO_ERROR) { log("cannot list network interfaces (error " + std::to_string(r) + ")"); return out; }
		for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()); a; a = a->Next) {
			if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
			std::string name;
			if (a->FriendlyName) {
				int n = ::WideCharToMultiByte(CP_UTF8, 0, a->FriendlyName, -1, nullptr, 0, nullptr, nullptr);
				if (n > 1) {
					name.resize(static_cast<std::size_t>(n - 1));
					::WideCharToMultiByte(CP_UTF8, 0, a->FriendlyName, -1, name.data(), n, nullptr, nullptr);
				}
			}
			for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
				if (!u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET) continue;
				auto const* sin = reinterpret_cast<sockaddr_in const*>(u->Address.lpSockaddr);
				out.push_back({name, ntohl(sin->sin_addr.s_addr), u->OnLinkPrefixLength});
			}
		}
#else
		ifaddrs* list = nullptr;
		if (::getifaddrs(&list) != 0) { log("cannot list network interfaces"); return out; }
		for (ifaddrs* i = list; i; i = i->ifa_next) {
			if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !i->ifa_netmask) continue;
			if (!(i->ifa_flags & IFF_UP) || !(i->ifa_flags & IFF_RUNNING) || (i->ifa_flags & IFF_LOOPBACK)) continue;
			std::uint32_t const addr = ntohl(reinterpret_cast<sockaddr_in const*>(i->ifa_addr)->sin_addr.s_addr);
			std::uint32_t const mask = ntohl(reinterpret_cast<sockaddr_in const*>(i->ifa_netmask)->sin_addr.s_addr);
			int prefix = 0;
			for (std::uint32_t m = mask; m & 0x80000000u; m <<= 1) ++prefix;
			out.push_back({i->ifa_name ? i->ifa_name : "?", addr, prefix});
		}
		::freeifaddrs(list);
#endif
		return out;
	}
}

std::vector<ScanNetwork> scanNetworks(std::function<void(std::string const&)> const& log) {
	std::vector<ScanNetwork> out;
	std::set<std::uint32_t> seen;  // Network addresses already covered (two interfaces on one network)
	std::size_t total = 0;
	for (Interface const& i: interfaces(log)) {
		std::string const where = i.name + " " + dotted(i.address) + "/" + std::to_string(i.prefix);
		if (!isPrivate(i.address)) { log("not scanning " + where + ": not a private network address"); continue; }
		if (i.prefix > 30) { log("not scanning " + where + ": no other addresses on it"); continue; }
		int prefix = i.prefix;
		if (prefix < 24) {
			log("network " + where + " is larger than /24: scanning only the /24 around this computer's address");
			prefix = 24;
		}
		std::uint32_t const mask = ~0u << (32 - prefix);
		std::uint32_t const network = i.address & mask;
		if (!seen.insert(network).second) continue;
		if (total >= scan::kMaxAddresses) {
			log("not scanning " + where + ": the limit of " + std::to_string(scan::kMaxAddresses) + " addresses is reached");
			continue;
		}
		ScanNetwork n;
		n.interfaceName = i.name;
		n.address = dotted(i.address);
		n.range = dotted(network) + "/" + std::to_string(prefix);
		// Every address but the network and broadcast addresses; this computer's own too (a phone app running here)
		for (std::uint32_t a = network + 1; a < (network | ~mask) && total < scan::kMaxAddresses; ++a, ++total) n.hosts.push_back(a);
		if (total >= scan::kMaxAddresses && n.hosts.size() < (~mask) - 1)
			log("scanning only " + std::to_string(n.hosts.size()) + " addresses of " + n.range + ": the limit is " + std::to_string(scan::kMaxAddresses) + " in all");
		if (!n.hosts.empty()) out.push_back(std::move(n));
	}
	return out;
}

ScanResult scanForPhones(std::uint16_t port, std::atomic<bool> const& cancel, std::function<void(std::string const&)> const& log) {
	ScanResult result;
	std::int64_t const started = nowUs();
	Winsock winsock;
	if (!winsock.ok) { result.error = "cannot start Winsock"; return result; }
	std::vector<std::uint32_t> hosts;
	std::vector<ScanNetwork> const networks = scanNetworks(log);
	for (ScanNetwork const& n: networks) {
		log("scanning " + n.range + " (" + n.interfaceName + ", this computer " + n.address + "): " + std::to_string(n.hosts.size()) + " addresses, TCP port " + std::to_string(port) + " only");
		hosts.insert(hosts.end(), n.hosts.begin(), n.hosts.end());
	}
	if (hosts.empty()) { result.error = "no private IPv4 network to scan"; return result; }

	for (std::size_t first = 0; first < hosts.size() && !cancel; first += scan::kBatch) {
		std::size_t const count = std::min(scan::kBatch, hosts.size() - first);
		std::vector<PollFd> fds;
		std::vector<std::uint32_t> addrs;
		for (std::size_t k = 0; k < count; ++k) {
			Socket s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
			if (s == kNoSocket) continue;
#ifdef _WIN32
			u_long nonBlocking = 1;
			::ioctlsocket(s, FIONBIO, &nonBlocking);
#else
			::fcntl(s, F_SETFL, ::fcntl(s, F_GETFL) | O_NONBLOCK);
			::fcntl(s, F_SETFD, FD_CLOEXEC);
#endif
			sockaddr_in sin{};
			sin.sin_family = AF_INET;
			sin.sin_port = htons(port);
			sin.sin_addr.s_addr = htonl(hosts[first + k]);
			int const r = ::connect(s, reinterpret_cast<sockaddr const*>(&sin), static_cast<socklen_t>(sizeof sin));
#ifdef _WIN32
			bool const pending = r != 0 && ::WSAGetLastError() == WSAEWOULDBLOCK;
#else
			bool const pending = r != 0 && errno == EINPROGRESS;
#endif
			if (r != 0 && !pending) { closeSocket(s); continue; }  // Refused at once (no route, ...)
			PollFd p{};
			p.fd = s;
			p.events = POLLOUT;
			fds.push_back(p);
			addrs.push_back(hosts[first + k]);
		}
		result.probed += count;
		// Wait for the batch, in short steps so that cancelling is quick
		std::vector<bool> done(fds.size(), false);
		std::int64_t const deadline = nowUs() + scan::kTimeoutMs * 1000;
		std::size_t remaining = fds.size();
		while (remaining > 0 && !cancel && nowUs() < deadline) {
			std::vector<PollFd> waiting;
			std::vector<std::size_t> index;
			for (std::size_t k = 0; k < fds.size(); ++k) if (!done[k]) { waiting.push_back(fds[k]); index.push_back(k); }
			int const n = pollSockets(waiting.data(), waiting.size(), 100);
			if (n <= 0) continue;
			for (std::size_t w = 0; w < waiting.size(); ++w) {
				if (!waiting[w].revents) continue;
				std::size_t const k = index[w];
				done[k] = true;
				--remaining;
				int err = 0;
				socklen_t len = sizeof err;
				::getsockopt(fds[k].fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len);
				if (err == 0 && (waiting[w].revents & POLLOUT) && !(waiting[w].revents & (POLLERR | POLLHUP)))
					result.open.push_back(dotted(addrs[k]));
			}
		}
		for (PollFd const& p: fds) closeSocket(p.fd);  // Accepted or not: nothing is sent
	}
	result.elapsedUs = nowUs() - started;
	return result;
}

}  // namespace netmike
