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
//     phone -> hub {"t":"hello","name":N,"colour":C,"analyzer":A,"analyzers":[A...],"modes":[M...]}   C: "#rrggbb",
//                                                         sRGB
//                                                         A: the pitch analysis it runs now (always
//                                                         "performous-analyzer" at first); "analyzers": every one it
//                                                         can run (missing from older phones: Performous' only).
//                                                         "modes": every mode it knows (missing from older
//                                                         phones: "pitch" and "audio" only)
//     hub -> phone {"t":"welcome","slot":I,"colour":C}       C: "#rrggbb", the colour Performous shows; another
//                                                         one if the request was too close to another microphone's
//     hub -> phone {"t":"ping","id":I,"t1":hubUs}           At least once a second: a phone that hears no ping for
//                                                         kHubSilenceLimitUs takes the hub as gone and ends the
//                                                         session (a crashed hub, or Wi-Fi out of reach, says nothing)
//     phone -> hub {"t":"pong","id":I,"t1":hubUs,"t2":phoneUs}
//     hub -> phone {"t":"mode","mode":"pitch"|"audio"|"idle"}  What to send: pitch (singing), audio (chatting)
//                                                         or nothing (idle: the hub has no use for either now;
//                                                         only to a phone that listed it). Every connection
//                                                         starts in pitch mode.
//     hub -> phone {"t":"analyzer","name":A}            Which pitch analysis to run (see PitchAnalyzer), one the
//                                                         phone listed. Every connection starts with Performous'.
//     phone -> hub {"t":"state","mode":M,"muted":B,"analyzer":A}   Right after hello, and whenever any changes. A
//                                                         muted phone sends neither pitch nor audio; only the phone's
//                                                         own user can mute or unmute it. "analyzer": missing from
//                                                         older phones (Performous').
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
/// A hub that hears nothing from a connected phone for this long ends the connection. Longer than kHubSilenceLimitUs, so
/// that the phone has given up too, and is listening again, when the hub tries it again.
constexpr std::int64_t kPhoneSilenceLimitUs = 4'000'000;

/// What a phone sends while not muted.
enum class SendMode {
	Pitch,  ///< The pitch it hears, for singing
	Audio,  ///< Its microphone, for chatting
	Idle,   ///< Nothing: the hub has no use for either now, so the app may turn the microphone off
};
char const* toString(SendMode mode);  ///< "pitch" / "audio" / "idle", as on the wire
std::optional<SendMode> parseSendMode(std::string_view text);

/// The pitch analysis a phone runs, which the hub chooses, so that a phone scores as the game's wired microphones do.
/// What a pitch frame (PitchFrame) holds depends on it:
///   Performous: Performous' Analyzer. freq: the tone's frequency, any value; stableDb: its stable level, dB.
///   Usdx:       UltraStar Deluxe's (analyzer/usdx/usdx_pitch.hh). freq: exactly the frequency of the semitone found
///               (440 Hz * 2^(n/12)), C2 to C6; stableDb: the loudest sample of the 4096-sample window, dBFS
///               (20 log10). The phone reports no tone only below kUsdxFloorDb; USDX's own threshold (5% to 60%)
///               and microphone boost are the game's to apply, to that level.
///   Vocaluxe:   Vocaluxe's (analyzer/vocaluxe/vocaluxe_pitch.hh). freq: exactly the frequency of the semitone found
///               (65.4064 Hz * 1.05946309436^n, n = ToneAbs), C2 to G#6: the median of the newest three 2048-sample
///               windows at 44.1 kHz, as Vocaluxe reads it each beat; it changes every 1024 samples (23 ms) and the
///               frames in between repeat it. stableDb: the newest window's loudest sample in its newer half, dBFS
///               (20 log10). No tone below Vocaluxe's own threshold, 0.02 (-34 dBFS), which the game never changes.
enum class PitchAnalyzer { Performous, Usdx, Vocaluxe };
/// "performous-analyzer" / "usdx-analyzer" / "vocaluxe-analyzer", as on the wire
char const* toString(PitchAnalyzer analyzer);
std::optional<PitchAnalyzer> parsePitchAnalyzer(std::string_view text);
/// Below this level (-50 dBFS) the USDX analysis reports no tone: under USDX's lowest threshold (5%, -26 dBFS) even
/// with its strongest microphone boost (+18 dB).
constexpr float kUsdxFloorDb = -50.0f;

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
/// reason in error.
std::optional<PairingInfo> parsePairing(std::string_view text, std::string& error);
std::optional<PairingInfo> parsePairing(std::string_view text);  ///< The same, for when the reason does not matter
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
/// An SDP without the ICE candidates that must not or need not be used: those with an address that is not local (see
/// isLocalAddress), and those of the other IP version than signallingHost, the numeric address of the peer's end of the
/// signalling connection. ICE prefers IPv6, and on a network with public IPv6 addresses would connect over those, which
/// both sides then refuse; the IP version that carries the signalling is known to work between the two.
std::string usableCandidatesOnly(std::string const& sdp, std::string const& signallingHost);

// ---- Pitch data ----

struct PitchFrame {
	std::int64_t captureUs = 0;  ///< Phone clock: centre of the analysis window that produced this frame
	float freq = 0.0f;           ///< Hz, 0 = no tone detected
	float stableDb = -200.0f;    ///< Level, dB: the tone's stable level, or the peak (see PitchAnalyzer)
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
/// Text the other side sent (not a name), for a log line or a status: sanitised, and in [ and ], so that nobody takes it
/// for our own words. Brackets in it become ( and ), so the ] that ends it is always ours. A user interface can show
/// what is between them differently.
std::string quoteForeign(std::string_view text, std::size_t maxChars = 80);

}  // namespace netmike
