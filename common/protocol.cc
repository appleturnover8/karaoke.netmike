// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#include "protocol.hh"

#ifdef NETMIKE_USE_MBEDTLS  // Android and other platforms without a system OpenSSL
#include <mbedtls/md.h>
#include <psa/crypto.h>
#else
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <stdexcept>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif

namespace netmike {

namespace {
	constexpr char const* kCrockford = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
	constexpr std::size_t kCodeBytes = 16;
	constexpr std::size_t kCodeChars = 26;  // ceil(128 / 5)

	void randomBytes(unsigned char* buf, std::size_t n) {
#ifdef NETMIKE_USE_MBEDTLS
		if (psa_crypto_init() != PSA_SUCCESS || psa_generate_random(buf, n) != PSA_SUCCESS)
			throw std::runtime_error("psa_generate_random failed");
#else
		if (RAND_bytes(buf, static_cast<int>(n)) != 1) throw std::runtime_error("RAND_bytes failed");
#endif
	}

	/// HMAC-SHA256 into out (32 bytes).
	void hmacSha256(std::string const& key, std::string const& msg, unsigned char* out) {
#ifdef NETMIKE_USE_MBEDTLS
		auto const* md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
		if (!md || mbedtls_md_hmac(md, reinterpret_cast<unsigned char const*>(key.data()), key.size(),
		  reinterpret_cast<unsigned char const*>(msg.data()), msg.size(), out) != 0)
			throw std::runtime_error("HMAC failed");
#else
		unsigned outLen = 0;
		if (!HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()),
		  reinterpret_cast<unsigned char const*>(msg.data()), msg.size(), out, &outLen) || outLen != 32)
			throw std::runtime_error("HMAC failed");
#endif
	}

	std::string toHex(unsigned char const* data, std::size_t n) {
		static char const* digits = "0123456789abcdef";
		std::string s;
		s.reserve(n * 2);
		for (std::size_t i = 0; i < n; ++i) {
			s += digits[data[i] >> 4];
			s += digits[data[i] & 0xF];
		}
		return s;
	}

	void appendU32BE(std::string& s, std::uint32_t v) {
		for (int shift = 24; shift >= 0; shift -= 8) s += static_cast<char>((v >> shift) & 0xFF);
	}

	template <typename T> void putLE(std::vector<std::byte>& out, T v) {
		for (std::size_t i = 0; i < sizeof(T); ++i) out.push_back(static_cast<std::byte>((static_cast<std::uint64_t>(v) >> (8 * i)) & 0xFF));
	}

	template <typename T> T getLE(std::byte const* p) {
		std::uint64_t v = 0;
		for (std::size_t i = 0; i < sizeof(T); ++i) v |= static_cast<std::uint64_t>(std::to_integer<unsigned>(p[i])) << (8 * i);
		return static_cast<T>(v);
	}

	std::uint32_t floatBits(float f) { std::uint32_t u; std::memcpy(&u, &f, sizeof u); return u; }
	float bitsFloat(std::uint32_t u) { float f; std::memcpy(&f, &u, sizeof f); return f; }

	int hexDigit(char ch) {
		if (ch >= '0' && ch <= '9') return ch - '0';
		if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
		if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
		return -1;
	}
}

char const* version() {
	return NETMIKE_VERSION;
}

char const* toString(SendMode mode) {
	switch (mode) {
	  case SendMode::Pitch: return "pitch";
	  case SendMode::Audio: return "audio";
	  case SendMode::Idle: return "idle";
	}
	return "?";
}

std::optional<SendMode> parseSendMode(std::string_view text) {
	if (text == "pitch") return SendMode::Pitch;
	if (text == "audio") return SendMode::Audio;
	if (text == "idle") return SendMode::Idle;
	return std::nullopt;
}

char const* toString(PitchAnalyzer analyzer) {
	switch (analyzer) {
	  case PitchAnalyzer::Performous: return "performous-analyzer";
	  case PitchAnalyzer::Usdx: return "usdx-analyzer";
	  case PitchAnalyzer::Vocaluxe: return "vocaluxe-analyzer";
	}
	return "?";
}

std::optional<PitchAnalyzer> parsePitchAnalyzer(std::string_view text) {
	if (text == "performous-analyzer") return PitchAnalyzer::Performous;
	if (text == "usdx-analyzer") return PitchAnalyzer::Usdx;
	if (text == "vocaluxe-analyzer") return PitchAnalyzer::Vocaluxe;
	return std::nullopt;
}

std::optional<std::uint32_t> parseColour(std::string_view text) {
	if (text.size() != 7 || text[0] != '#') return std::nullopt;
	std::uint32_t rgb = 0;
	for (char ch: text.substr(1)) {
		int const digit = hexDigit(ch);
		if (digit < 0) return std::nullopt;
		rgb = rgb << 4 | static_cast<std::uint32_t>(digit);
	}
	return rgb;
}

std::string formatColour(std::uint32_t rgb) {
	char text[8];
	std::snprintf(text, sizeof text, "#%06x", static_cast<unsigned>(rgb & 0xFFFFFF));
	return text;
}

std::int64_t nowUs() {
	return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string generatePairingCode() {
	unsigned char bytes[kCodeBytes];
	randomBytes(bytes, sizeof bytes);
	std::string code;
	unsigned bits = 0, nbits = 0;
	for (unsigned char b: bytes) {
		bits = (bits << 8) | b;
		nbits += 8;
		while (nbits >= 5) {
			code += kCrockford[(bits >> (nbits - 5)) & 31];
			nbits -= 5;
		}
	}
	if (nbits > 0) code += kCrockford[(bits << (5 - nbits)) & 31];
	return code;
}

std::optional<std::string> normalisePairingCode(std::string_view input) {
	std::string code;
	for (char ch: input) {
		if (ch == '-' || ch == ' ') continue;
		char c = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
		if (c == 'O') c = '0';
		if (c == 'I' || c == 'L') c = '1';
		if (!std::strchr(kCrockford, c) || c == '\0') return std::nullopt;
		code += c;
	}
	if (code.size() != kCodeChars) return std::nullopt;
	return code;
}

std::string formatPairingCode(std::string_view code) {
	std::string out;
	for (std::size_t i = 0; i < code.size(); ++i) {
		if (i && i % 4 == 0) out += '-';
		out += code[i];
	}
	return out;
}

namespace {
	bool isUnreserved(unsigned char c) { return std::isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~'; }

	std::string percentEncode(std::string_view s) {
		static char const* digits = "0123456789ABCDEF";
		std::string out;
		for (char ch: s) {
			auto c = static_cast<unsigned char>(ch);
			if (isUnreserved(c)) { out += ch; continue; }
			out += '%';
			out += digits[c >> 4];
			out += digits[c & 0xF];
		}
		return out;
	}

	std::optional<std::string> percentDecode(std::string_view s) {
		auto hex = [](char c) -> int {
			if (c >= '0' && c <= '9') return c - '0';
			c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
			return c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
		};
		std::string out;
		for (std::size_t i = 0; i < s.size(); ++i) {
			if (s[i] == '+') { out += ' '; continue; }
			if (s[i] != '%') { out += s[i]; continue; }
			if (i + 2 >= s.size()) return std::nullopt;
			int hi = hex(s[i + 1]), lo = hex(s[i + 2]);
			if (hi < 0 || lo < 0) return std::nullopt;
			out += static_cast<char>(hi * 16 + lo);
			i += 2;
		}
		return out;
	}

	bool startsWithNoCase(std::string_view s, std::string_view prefix) {
		return s.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), s.begin(),
		  [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); });
	}
}

std::string pairingUri(PairingInfo const& info) {
	std::string uri = std::string(kPairingUriPrefix) + "v=" + std::to_string(kProtocolVersion) + "&code=" + info.code;
	if (!info.hubName.empty()) uri += "&hub=" + percentEncode(info.hubName);
	return uri;
}

std::optional<PairingInfo> parsePairing(std::string_view text, std::string& error) {
	auto fail = [&](char const* why) -> std::optional<PairingInfo> {
		error = why;
		return std::nullopt;
	};
	auto first = text.find_first_not_of(" \t\r\n");
	if (first == std::string_view::npos) return fail("empty");
	text = text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
	if (!startsWithNoCase(text, kPairingUriPrefix)) {
		if (startsWithNoCase(text, "netmike:")) return fail("not a Net Mike pairing code");
		auto code = normalisePairingCode(text);
		if (!code) return fail("not a pairing code: expected 26 letters and digits, or a Net Mike QR code");
		return PairingInfo{*code, ""};
	}
	std::string_view query = text.substr(std::string_view(kPairingUriPrefix).size());
	query = query.substr(0, query.find('#'));
	PairingInfo info;
	bool haveVersion = false, haveCode = false;
	while (!query.empty()) {
		std::string_view param = query.substr(0, query.find('&'));
		query.remove_prefix(std::min(query.size(), param.size() + 1));
		auto eq = param.find('=');
		if (eq == std::string_view::npos) continue;
		std::string_view key = param.substr(0, eq);
		auto value = percentDecode(param.substr(eq + 1));
		if (!value) return fail("malformed Net Mike QR code");
		if (key == "v") {
			if (value->empty() || value->size() > 4 || !std::all_of(value->begin(), value->end(), [](char c) { return c >= '0' && c <= '9'; }))
				return fail("malformed Net Mike QR code");
			int v = std::stoi(*value);
			if (v > kProtocolVersion) return fail("this QR code is for a newer Net Mike: update the app");
			if (v < kProtocolVersion) return fail("this QR code is for an older Performous: update Performous");
			haveVersion = true;
		} else if (key == "code") {
			auto code = normalisePairingCode(*value);
			if (!code) return fail("the QR code holds an invalid pairing code");
			info.code = *code;
			haveCode = true;
		} else if (key == "hub") {
			info.hubName = sanitiseName(*value, 40);
		}
	}
	if (!haveVersion || !haveCode) return fail("incomplete Net Mike QR code");
	return info;
}

std::optional<PairingInfo> parsePairing(std::string_view text) {
	std::string error;
	return parsePairing(text, error);
}

std::string randomNonce() {
	unsigned char bytes[32];
	randomBytes(bytes, sizeof bytes);
	return toHex(bytes, sizeof bytes);
}

std::string mac(std::string const& code, std::string_view label, std::initializer_list<std::string_view> parts) {
	std::string msg;
	auto add = [&](std::string_view part) {
		appendU32BE(msg, static_cast<std::uint32_t>(part.size()));
		msg.append(part);
	};
	add("netmike1");
	add(label);
	for (auto part: parts) add(part);
	unsigned char out[32];
	hmacSha256(code, msg, out);
	return toHex(out, sizeof out);
}

bool macEqual(std::string const& a, std::string const& b) {
	if (a.size() != b.size()) return false;  // MAC lengths are public
	// Constant time: no early exit, so timing does not reveal how much of a guess matched
	unsigned char diff = 0;
	for (std::size_t i = 0; i < a.size(); ++i) diff = static_cast<unsigned char>(diff | (a[i] ^ b[i]));
	return diff == 0;
}

bool isLocalAddress(std::string const& ip) {
	unsigned char a[16];
	if (inet_pton(AF_INET, ip.c_str(), a) == 1) {
		return a[0] == 10 || a[0] == 127
		  || (a[0] == 172 && (a[1] & 0xF0) == 16)
		  || (a[0] == 192 && a[1] == 168)
		  || (a[0] == 169 && a[1] == 254);
	}
	std::string v6 = ip.substr(0, ip.find('%'));  // Drop a zone index (fe80::1%eth0)
	if (inet_pton(AF_INET6, v6.c_str(), a) == 1) {
		static unsigned char const loopback[16] = {0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,1};
		static unsigned char const mapped[12] = {0,0,0,0, 0,0,0,0, 0,0,0xFF,0xFF};
		if (std::memcmp(a, loopback, 16) == 0) return true;
		if (a[0] == 0xFE && (a[1] & 0xC0) == 0x80) return true;  // fe80::/10 link-local
		if ((a[0] & 0xFE) == 0xFC) return true;                   // fc00::/7 unique local
		if (std::memcmp(a, mapped, 12) == 0) {
			return isLocalAddress(std::to_string(a[12]) + "." + std::to_string(a[13]) + "." + std::to_string(a[14]) + "." + std::to_string(a[15]));
		}
	}
	return false;
}

std::string hostOf(std::string const& address) {
	if (!address.empty() && address.front() == '[') {
		auto end = address.find(']');
		return end == std::string::npos ? address : address.substr(1, end - 1);
	}
	auto colon = address.rfind(':');
	// More than one colon without brackets: a bare IPv6 address
	if (colon == std::string::npos || address.find(':') != colon) return address;
	return address.substr(0, colon);
}

std::string usableCandidatesOnly(std::string const& sdp, std::string const& signallingHost) {
	auto isIpv6 = [](std::string const& host) {
		// An IPv4 peer of a dual-stack socket can show up as ::ffff:1.2.3.4
		return host.find(':') != std::string::npos && host.find('.') == std::string::npos;
	};
	constexpr std::string_view prefix = "a=candidate:";
	std::string out;
	for (std::size_t pos = 0; pos < sdp.size();) {
		std::size_t const eol = sdp.find('\n', pos);
		std::string const line = sdp.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos + 1);
		pos += line.size();
		if (line.compare(0, prefix.size(), prefix) == 0) {
			// a=candidate:<foundation> <component> <transport> <priority> <address> <port> typ ...
			std::istringstream fields(line);
			std::string skipped, address;
			fields >> skipped >> skipped >> skipped >> skipped >> address;
			if (!isLocalAddress(address) || isIpv6(address) != isIpv6(signallingHost)) continue;
		}
		out += line;
	}
	return out;
}

std::vector<std::byte> encodePitchPacket(std::uint32_t firstSeq, PitchFrame const* frames, std::size_t count) {
	if (count > kMaxFramesPerPacket) throw std::invalid_argument("too many frames for one packet");
	std::vector<std::byte> out;
	out.reserve(8 + 16 * count);
	putLE<std::uint8_t>(out, kProtocolVersion);
	putLE<std::uint8_t>(out, 1);
	putLE<std::uint16_t>(out, static_cast<std::uint16_t>(count));
	putLE<std::uint32_t>(out, firstSeq);
	for (std::size_t i = 0; i < count; ++i) {
		putLE<std::uint64_t>(out, static_cast<std::uint64_t>(frames[i].captureUs));
		putLE<std::uint32_t>(out, floatBits(frames[i].freq));
		putLE<std::uint32_t>(out, floatBits(frames[i].stableDb));
	}
	return out;
}

bool decodePitchPacket(std::byte const* data, std::size_t size, std::uint32_t& firstSeq, std::vector<PitchFrame>& out) {
	if (size < 8) return false;
	if (getLE<std::uint8_t>(data) != kProtocolVersion || getLE<std::uint8_t>(data + 1) != 1) return false;
	std::size_t count = getLE<std::uint16_t>(data + 2);
	if (count == 0 || count > kMaxFramesPerPacket || size != 8 + 16 * count) return false;
	std::vector<PitchFrame> frames(count);
	for (std::size_t i = 0; i < count; ++i) {
		std::byte const* p = data + 8 + 16 * i;
		PitchFrame& f = frames[i];
		f.captureUs = static_cast<std::int64_t>(getLE<std::uint64_t>(p));
		f.freq = bitsFloat(getLE<std::uint32_t>(p + 8));
		f.stableDb = bitsFloat(getLE<std::uint32_t>(p + 12));
		if (!std::isfinite(f.freq) || !(f.freq == 0.0f || (f.freq >= 20.0f && f.freq <= 5000.0f))) return false;
		if (std::isnan(f.stableDb) || f.stableDb > 50.0f) return false;
		if (f.stableDb < -200.0f) f.stableDb = -200.0f;  // The analyzer reports silence as -inf
	}
	firstSeq = getLE<std::uint32_t>(data + 4);
	out.insert(out.end(), frames.begin(), frames.end());
	return true;
}

std::vector<std::byte> encodeAudioPacket(std::uint32_t seq, std::int64_t captureUs, std::uint8_t const* opus, std::size_t size) {
	if (size == 0 || size > kMaxOpusPacket) throw std::invalid_argument("bad Opus packet size");
	std::vector<std::byte> out;
	out.reserve(16 + size);
	putLE<std::uint8_t>(out, kProtocolVersion);
	putLE<std::uint8_t>(out, 2);
	putLE<std::uint16_t>(out, 0);
	putLE<std::uint32_t>(out, seq);
	putLE<std::uint64_t>(out, static_cast<std::uint64_t>(captureUs));
	for (std::size_t i = 0; i < size; ++i) out.push_back(static_cast<std::byte>(opus[i]));
	return out;
}

bool decodeAudioPacket(std::byte const* data, std::size_t size, std::uint32_t& seq, std::int64_t& captureUs,
  std::uint8_t const*& opus, std::size_t& opusSize) {
	constexpr std::size_t header = 16;
	if (size <= header || size > header + kMaxOpusPacket) return false;
	if (getLE<std::uint8_t>(data) != kProtocolVersion || getLE<std::uint8_t>(data + 1) != 2 || getLE<std::uint16_t>(data + 2) != 0) return false;
	seq = getLE<std::uint32_t>(data + 4);
	captureUs = static_cast<std::int64_t>(getLE<std::uint64_t>(data + 8));
	opus = reinterpret_cast<std::uint8_t const*>(data + header);
	opusSize = size - header;
	return true;
}

std::string sanitiseName(std::string_view name, std::size_t maxChars) {
	std::string out;
	std::size_t chars = 0;
	auto const* s = reinterpret_cast<unsigned char const*>(name.data());
	std::size_t i = 0, n = name.size();
	while (i < n && chars < maxChars) {
		unsigned char c = s[i];
		std::size_t len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
		if (len == 0 || i + len > n) { ++i; continue; }  // Invalid lead byte or truncated sequence
		std::uint32_t cp = len == 1 ? c : c & (0xFF >> (len + 1));
		bool ok = true;
		for (std::size_t k = 1; k < len; ++k) {
			if ((s[i + k] & 0xC0) != 0x80) { ok = false; break; }
			cp = (cp << 6) | (s[i + k] & 0x3F);
		}
		static std::uint32_t const minForLen[] = {0, 0, 0x80, 0x800, 0x10000};
		if (!ok || cp < minForLen[len] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) { ++i; continue; }
		bool control = cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp <= 0x9F)
		  || (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2066 && cp <= 0x2069);  // Bidi overrides can spoof text
		if (!control) {
			out.append(name.substr(i, len));
			++chars;
		}
		i += len;
	}
	auto first = out.find_first_not_of(' ');
	if (first == std::string::npos) return "";
	return out.substr(first, out.find_last_not_of(' ') - first + 1);
}

std::string quoteForeign(std::string_view text, std::size_t maxChars) {
	std::string inner = sanitiseName(text, maxChars);
	std::replace(inner.begin(), inner.end(), '[', '(');
	std::replace(inner.begin(), inner.end(), ']', ')');
	return "[" + inner + "]";
}

}  // namespace netmike
