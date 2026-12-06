// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
// Net Mike test hub: the Performous side of network microphones, as a console monitor.

#include "audio_out.hh"
#include "hub.hh"
#include "pairing_qr.hh"
#include "piano.hh"
#include "protocol.hh"
#include "ui.hh"

#include <rtc/rtc.hpp>

#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <vector>

namespace {
	void usage(char const* argv0) {
		std::cout << "Net Mike test hub " << netmike::version() << ". Copyright (C) 2026 appleturnover8.\n"
		  "Free software under the GNU GPL, version 3 or later; it comes with NO WARRANTY. See LICENSE.\n\n"
		  "Usage: " << argv0 << " [options]\n"
		  "  --slots N           Net Mike connections to accept at start (default 4; 0: not accepting)\n"
		  "  --code CODE         Pairing code to use (default: a new random one each run)\n"
		  "  --name NAME         Name the phone shows for this hub (default: the host name)\n"
		  "  --no-qr             Do not open the pairing QR code at start (Microphones > Pairing QR code does)\n"
		  "  --speakers-off      Start with speakers off: phones in audio mode are received but not played\n"
		  "  --no-piano          Start with the piano off (Audio > Piano on/off): pitch data is not played as notes\n"
		  "  --peer HOST[:PORT]  Also connect to this Net Mike; numeric local address (repeatable)\n"
		  "  --no-mdns           Do not look for Net Mikes with mDNS\n"
		  "  --analyzer NAME     Pitch analysis to ask phones for: performous (default), usdx (UltraStar Deluxe's)\n"
		  "                      or vocaluxe\n"
		  "  --no-scan           Never scan the network for Net Mikes by itself (the fallback when mDNS finds none;\n"
		  "                      Microphones > Scan network now still does)\n"
		  "  --log FILE          Log file (default testhub.log)\n"
		  "  --verbose           Include libdatachannel debug output in the log\n";
	}

	/// Thread-safe, timestamped log file.
	class LogFile {
	  public:
		explicit LogFile(std::string const& path): m_out(path, std::ios::app) {}
		bool ok() const { return m_out.good(); }
		void write(std::string const& msg) {
			auto now = std::chrono::system_clock::now();
			std::time_t t = std::chrono::system_clock::to_time_t(now);
			auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
			char stamp[32];
			std::strftime(stamp, sizeof stamp, "%H:%M:%S", std::localtime(&t));
			std::lock_guard<std::mutex> l(m_mutex);
			m_out << stamp << '.' << (ms < 100 ? (ms < 10 ? "00" : "0") : "") << ms << "  " << msg << std::endl;
		}
	  private:
		std::mutex m_mutex;
		std::ofstream m_out;
	};
}

int main(int argc, char** argv) {
	netmike::HubOptions opt;
	opt.initialSlots = 4;  // A test tool: ready at once. The Hub itself (for Performous) still defaults to 0.
	std::string logPath = "testhub.log";
	std::string code;
	std::string hubName;
	bool verbose = false, showQr = true, speakers = true, pianoOn = true;
	for (int i = 1; i < argc; ++i) {
		std::string arg = argv[i];
		auto value = [&]() -> std::string {
			if (i + 1 >= argc) { std::cerr << arg << " needs a value\n"; std::exit(2); }
			return argv[++i];
		};
		if (arg == "--slots") {
			try { opt.initialSlots = std::stoul(value()); } catch (std::exception const&) { std::cerr << "--slots needs a number\n"; return 2; }
		}
		else if (arg == "--code") code = value();
		else if (arg == "--name") hubName = value();
		else if (arg == "--no-qr") showQr = false;
		else if (arg == "--speakers-off") speakers = false;
		else if (arg == "--no-piano") pianoOn = false;
		else if (arg == "--peer") {
			std::string v = value();
			std::string host = netmike::hostOf(v);
			std::uint16_t port = netmike::kDefaultPort;
			std::string rest = v.substr(v.front() == '[' ? v.find(']') + 1 : host.size());
			if (!rest.empty() && rest.front() == ':') {
				try { port = static_cast<std::uint16_t>(std::stoul(rest.substr(1))); } catch (std::exception const&) { std::cerr << "bad port in --peer " << v << "\n"; return 2; }
			}
			if (!netmike::isLocalAddress(host)) { std::cerr << "--peer " << v << ": must be a numeric local-network address\n"; return 2; }
			opt.manualPeers.emplace_back(host, port);
		}
		else if (arg == "--no-mdns") opt.mdns = false;
		else if (arg == "--no-scan") opt.scanFallback = false;
		else if (arg == "--analyzer") {
			std::string v = value();
			auto a = netmike::parsePitchAnalyzer(v.find('-') == std::string::npos ? v + "-analyzer" : v);
			if (!a) { std::cerr << "--analyzer must be performous, usdx or vocaluxe\n"; return 2; }
			opt.analyzer = *a;
		}
		else if (arg == "--log") logPath = value();
		else if (arg == "--verbose") verbose = true;
		else if (arg == "-h" || arg == "--help") { usage(argv[0]); return 0; }
		else { std::cerr << "Unknown option " << arg << "\n"; usage(argv[0]); return 2; }
	}
	if (code.empty()) code = netmike::generatePairingCode();
	auto normalised = netmike::normalisePairingCode(code);
	if (!normalised) { std::cerr << "--code must be a 26-character pairing code (as printed by testhub)\n"; return 2; }
	opt.pairingCode = *normalised;
	if (hubName.empty()) {
		char host[256] = {};
		if (gethostname(host, sizeof host - 1) == 0) hubName = host;
	}
	hubName = netmike::sanitiseName(hubName, 40);

	LogFile log(logPath);
	if (!log.ok()) { std::cerr << "Cannot open log file " << logPath << "\n"; return 1; }
	log.write("---- testhub started; pairing code " + netmike::formatPairingCode(opt.pairingCode));
	log.write(std::string("Net Mike version ") + netmike::version());
	opt.log = [&log](std::string const& msg) { log.write(msg); };
	netmike::PairingQr qr(netmike::pairingUri({opt.pairingCode, hubName}), netmike::formatPairingCode(opt.pairingCode));
	auto showPairingQr = [&log, &qr] {
		std::string result = qr.show();
		log.write(result);
		return result;
	};
	std::string startNotice;
	if (showQr) startNotice = showPairingQr();
	rtc::InitLogger(verbose ? rtc::LogLevel::Debug : rtc::LogLevel::Warning, [&log](rtc::LogLevel level, std::string msg) {
		char const* names[] = {"none", "fatal", "error", "warning", "info", "debug", "verbose"};
		log.write(std::string("[rtc ") + names[static_cast<int>(level)] + "] " + msg);
	});

	int rc = 0;
	{
		netmike::Hub hub(opt);
		netmike::Piano piano(hub);  // Pitch data played as notes
		piano.setEnabled(pianoOn);
		// Stops before piano and hub go
		netmike::AudioOut audio([&hub, &piano](float* out, std::size_t frames) {
			hub.mixAudio(out, frames);
			piano.render(out, frames);
		});
		audio.setEnabled(speakers);
		log.write(audio.ok() ? "Audio output: " + audio.device() + (speakers ? "" : " (speakers off)") + (pianoOn ? "" : " (piano off)")
		  : "No audio output: " + audio.error());
		rc = runUi(hub, logPath, showPairingQr, startNotice, audio, piano);
	}
	rtc::Cleanup().wait_for(std::chrono::seconds(2));
	log.write("---- testhub exited");
	return rc;
}
