// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#pragma once

// Net Mike wire protocol, version 1. Shared by the hub (Performous side) and the phone side.
//
// Roles: the phone LISTENS (TLS WebSocket server, advertised over mDNS as _netmike._tcp) and the hub CONNECTS
// OUT to it, so Performous never needs an inbound firewall rule. Everything after signalling travels over a
// WebRTC peer connection (DTLS-encrypted SCTP over ICE) that the hub also initiates.
//
// Signalling (JSON text messages on the WebSocket; the TLS certificate is self-signed and not trusted, so every
// message that matters is authenticated with HMAC-SHA256 keyed by the pairing code):
//   phone -> hub   {"t":"challenge","v":1,"nonce":Np}
//   hub   -> phone {"t":"auth","nonce":Nh,"mac":MAC("hub-auth",Np,Nh)}
//   phone -> hub   {"t":"auth-ok","mac":MAC("phone-auth",Np,Nh)}
//   hub   -> phone {"t":"offer","sdp":S,"mac":MAC("offer",Np,Nh,S)}
//   phone -> hub   {"t":"answer","sdp":S,"mac":MAC("answer",Np,Nh,S)}
// The SDP carries each side's DTLS certificate fingerprint, so authenticating the SDP authenticates the DTLS
// session: a man in the middle without the pairing code can neither read nor alter anything after this point.
// The WebSocket is closed once the peer connection is up.
//
// Data channels, both created by the hub:
//   "control" reliable, ordered, JSON:
//     phone -> hub {"t":"hello","name":N,"colour":C,"analyzer":A}   C: "#rrggbb", sRGB
//     hub -> phone {"t":"welcome","slot":I,"colour":C}       C: "#rrggbb", the colour Performous shows; another
//                                                         one if the request was too close to another microphone's
//     hub -> phone {"t":"ping","id":I,"t1":hubUs}           At least once a second: a phone that hears no ping for
//                                                         kHubSilenceLimitUs takes the hub as gone and ends the
//                                                         session (a crashed hub, or Wi-Fi out of reach, says nothing)
//     phone -> hub {"t":"pong","id":I,"t1":hubUs,"t2":phoneUs}
//     hub -> phone {"t":"mode","mode":"pitch"|"audio"}  What to send: pitch (singing) or audio (chatting). Every
//                                                         connection starts in pitch mode.
//     phone -> hub {"t":"state","mode":M,"muted":B}     Right after hello, and whenever either changes. A muted
//                                                         phone sends neither pitch nor audio; only the phone's own
//                                                         user can mute or unmute it.
//   "pitch" unordered, no retransmits, binary packets (see encodePitchPacket). Each packet repeats the most
//     recent frames, so a lost packet costs nothing as long as a later one arrives.
//   "audio" unordered, no retransmits, binary packets (see encodeAudioPacket): 20 ms of Opus, 48 kHz mono, each.
//     A lost packet is concealed by the decoder (or recovered from the next packet's forward error correction).

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace netmike {

/// Net Mike's own version, "x.y.z" (from the VERSION file), for logs. Not the protocol's version.
char const* version();
constexpr int kProtocolVersion = 1;
constexpr char const* kServiceType = "_netmike._tcp";
constexpr std::uint16_t kDefaultPort = 47300;
constexpr char const* kWebSocketPath = "/netmike/1";
constexpr std::size_t kMaxSignallingMessage = 64 * 1024;
constexpr char const* kControlLabel = "control";
constexpr char const* kPitchLabel = "pitch";
constexpr char const* kAudioLabel = "audio";
/// A connected phone that hears no ping from the hub for this long ends the session (see the protocol above)
constexpr std::int64_t kHubSilenceLimitUs = 3'000'000;

/// What a phone sends while not muted.
enum class SendMode { Pitch, Audio };
char const* toString(SendMode mode);  ///< "pitch" / "audio", as on the wire
std::optional<SendMode> parseSendMode(std::string_view text);

/// A colour as on the wire, "#rrggbb" (either case), as 0xRRGGBB; nullopt for anything else.
std::optional<std::uint32_t> parseColour(std::string_view text);
/// 0xRRGGBB as on the wire: "#rrggbb".
std::string formatColour(std::uint32_t rgb);

/// Microsecond monotonic clock. Each side uses its own; the hub estimates the offset with ping/pong.
std::int64_t nowUs();

// ---- Pairing and authentication ----

/// A new random 128-bit pairing code, as 26 Crockford base32 characters.
std::string generatePairingCode();
/// Upper-cases, drops separators and maps look-alike characters; nullopt unless it is a valid 26-character code.
std::optional<std::string> normalisePairingCode(std::string_view input);
/// Groups a normalised code for display: XXXX-XXXX-...
std::string formatPairingCode(std::string_view code);
/// What a pairing QR code carries, as a URI: netmike://pair?v=1&code=CODE&hub=NAME
/// The hub connects to the phone, so the phone needs no address: only the code, and the hub's name to show.
/// Unknown query parameters are ignored, so later versions can add some.
struct PairingInfo {
	std::string code;     ///< Normalised pairing code
	std::string hubName;  ///< For display only; may be empty
};
constexpr char const* kPairingUriPrefix = "netmike://pair?";
std::string pairingUri(PairingInfo const& info);
/// Accepts a pairing URI (scanned or pasted) or a bare pairing code (typed). nullopt if it is neither, with the
/// reason in *error if given.
std::optional<PairingInfo> parsePairing(std::string_view text, std::string* error = nullptr);
/// 32 random bytes as hex.
std::string randomNonce();
/// HMAC-SHA256 (hex) keyed by the normalised pairing code over the length-prefixed protocol tag, label and parts.
std::string mac(std::string const& code, std::string_view label, std::initializer_list<std::string_view> parts);
/// Constant-time comparison of two MACs.
bool macEqual(std::string const& a, std::string const& b);

// ---- Addresses ----

/// True for loopback, private (RFC 1918), link-local and IPv6 unique-local addresses. Rejects everything else,
/// including names: callers must pass a numeric address.
bool isLocalAddress(std::string const& ip);
/// "1.2.3.4:5" or "[::1]:5" -> "1.2.3.4" / "::1".
std::string hostOf(std::string const& address);

// ---- Pitch data ----

struct PitchFrame {
	std::int64_t captureUs = 0;  ///< Phone clock: centre of the analysis window that produced this frame
	float freq = 0.0f;           ///< Hz, 0 = no tone detected
	float stableDb = -200.0f;    ///< Analyzer's stable level, dB
};

constexpr std::size_t kMaxFramesPerPacket = 32;
/// Packet: u8 version, u8 type (1 = pitch), u16 frame count, u32 sequence number of the first frame,
/// then per frame: i64 captureUs, f32 freq, f32 stableDb. Little-endian.
std::vector<std::byte> encodePitchPacket(std::uint32_t firstSeq, PitchFrame const* frames, std::size_t count);
/// Validates sizes and values; false (and nothing appended) on any malformed input.
bool decodePitchPacket(std::byte const* data, std::size_t size, std::uint32_t& firstSeq, std::vector<PitchFrame>& out);

// ---- Audio data ----

constexpr int kAudioRate = 48000;
constexpr int kAudioFrameSamples = 960;     ///< 20 ms at kAudioRate
constexpr std::size_t kMaxOpusPacket = 1275;  ///< The largest Opus packet for one frame
/// Packet: u8 version, u8 type (2 = audio), u16 zero, u32 sequence number, i64 captureUs (phone clock, first
/// sample of the frame), then one Opus packet of 1 to kMaxOpusPacket bytes. Little-endian.
std::vector<std::byte> encodeAudioPacket(std::uint32_t seq, std::int64_t captureUs, std::uint8_t const* opus, std::size_t size);
/// Validates the header and size; on success opus/opusSize point into data.
bool decodeAudioPacket(std::byte const* data, std::size_t size, std::uint32_t& seq, std::int64_t& captureUs,
  std::uint8_t const*& opus, std::size_t& opusSize);

/// Valid UTF-8 only, no control characters, at most maxChars code points. Empty input -> "".
std::string sanitiseName(std::string_view name, std::size_t maxChars = 24);

}  // namespace netmike
