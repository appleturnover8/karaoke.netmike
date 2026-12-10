// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
// netmiked, the Net Mike Daemon, a Microphone Receiver: accepts phones as a karaoke game does, asks them for their voice, and gives each one a
// microphone in the sound system, for applications that know nothing of Net Mike.

#include "hub.hh"
#include "pipewire_mics.hh"
#include "protocol.hh"
#include "settings.hh"

#include <qrcodegen.hpp>
#include <rtc/rtc.hpp>

#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/signalfd.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
	constexpr int kExitFailure = 1, kExitUsage = 2;  // netmiked.service does not restart after kExitUsage

	void usage(char const* argv0) {
		netmike::Settings const defaults;
		std::cout << "Net Mike Daemon " << netmike::version() << ". Copyright (C) 2026 appleturnover8.\n"
		  "Free software under the GNU GPL, version 3 or later; it comes with NO WARRANTY. See LICENSE.\n\n"
		  "A Microphone Receiver: makes phones that run the Net Mike app microphones for every application, through PipeWire.\n\n"
		  "Usage: " << argv0 << " [options]\n"
		  "  --pair              Show the pairing QR code, and exit. Works while netmiked is running\n"
		  "  --new-code          Make a new pairing code, show it, and exit. Every phone must be paired again\n"
		  "  --config FILE       Settings to read (default " << netmike::defaultConfigPath() << ", if there is one)\n"
		  "  --verbose           Log every step of each connection, statistics every 5 s, and libdatachannel's messages\n\n"
		  "Settings. In the file as \"mics = 4\", with # before comments; these here come before the file's:\n"
		  "  --mics N            Microphones, and so phones at once (default " << defaults.mics << ", at most " << netmike::Hub::kMaxSlots << ")\n"
		  "  --gain DB           How much louder to make phones' voices (default " << defaults.gainDb << ")\n"
		  "  --buffer MS         Sound to hold back against network hiccups (default " << defaults.bufferMs << "; 20 to 300). Less means less\n"
		  "                      delay, and gaps in the sound if it is too little\n"
		  "  --name NAME         This computer's name in the pairing QR code (default: the host name)\n"
		  "  --peer HOST[:PORT]  Also connect to this phone; numeric local address (repeatable)\n"
		  "  --mdns yes|no       Look for phones with mDNS (default yes)\n"
		  "  --scan yes|no       Scan the local network for phones, every 2 minutes, while mDNS finds none (default no)\n";
	}

	std::mutex outputMutex;  ///< Log lines come from several threads; a QR code must not be broken up by one

	/// One line at a time to standard output, with the time unless that is the journal, which adds its own
	void print(std::string const& line) {
		static bool const stamped = !std::getenv("JOURNAL_STREAM");
		std::lock_guard<std::mutex> l(outputMutex);
		if (stamped) {
			std::time_t const now = std::time(nullptr);
			std::tm local{};
			char stamp[32];
			std::strftime(stamp, sizeof stamp, "%H:%M:%S  ", localtime_r(&now, &local));
			std::cout << stamp;
		}
		std::cout << line << std::endl;
	}

	/// The QR code in text, two modules to a character, black on white whatever the terminal's colours are.
	/// again: Enter shows it again (say so)
	void printPairing(std::string const& code, std::string const& name, bool again = false) {
		std::lock_guard<std::mutex> l(outputMutex);
		auto const qr = qrcodegen::QrCode::encodeText(netmike::pairingUri({code, name}).c_str(), qrcodegen::QrCode::Ecc::LOW);
		constexpr int quiet = 4;  // Modules of white around it, as the QR specification requires
		bool const colour = ::isatty(STDOUT_FILENO);
		std::cout << "\nScan this with the Net Mike app on each phone:\n\n";
		for (int y = -quiet; y < qr.getSize() + quiet; y += 2) {
			if (colour) std::cout << "\033[38;2;0;0;0;48;2;255;255;255m";
			for (int x = -quiet; x < qr.getSize() + quiet; ++x) {
				bool const top = qr.getModule(x, y), bottom = qr.getModule(x, y + 1);  // False outside it
				std::cout << (top ? (bottom ? "█" : "▀") : (bottom ? "▄" : " "));
			}
			std::cout << (colour ? "\033[0m\n" : "\n");
		}
		std::cout << "\nor type in: " << netmike::formatPairingCode(code) << "\n\n";
		if (again) std::cout << "Press Enter to show this again.\n\n";
		std::cout << std::flush;
	}

	/// Held while netmiked runs: two with the same pairing code would take each other's phones
	class RunLock {
	  public:
		RunLock() {
			char const* const dir = std::getenv("XDG_RUNTIME_DIR");
			std::string const path = dir && *dir == '/' ? std::string(dir) + "/netmiked.lock" : netmike::pairingCodePath() + ".lock";
			std::filesystem::create_directories(std::filesystem::path(path).parent_path());
			m_fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, S_IRUSR | S_IWUSR);
			if (m_fd < 0) throw std::runtime_error("cannot open " + path + ": " + std::strerror(errno));
			m_held = ::flock(m_fd, LOCK_EX | LOCK_NB) == 0;
		}
		~RunLock() { if (m_fd >= 0) ::close(m_fd); }
		RunLock(RunLock const&) = delete;
		RunLock& operator=(RunLock const&) = delete;
		bool held() const { return m_held; }
	  private:
		int m_fd = -1;
		bool m_held = false;
	};

	/// Louder, and where that would be too loud, bent instead of cut off
	void amplify(float* samples, std::size_t count, float gain) {
		constexpr float knee = 0.7f;
		for (std::size_t i = 0; i < count; ++i) {
			float const v = samples[i] * gain, size = std::fabs(v);
			samples[i] = size <= knee ? v : std::copysign(knee + (1.0f - knee) * std::tanh((size - knee) / (1.0f - knee)), v);
		}
	}

	/// Whether netmiked may read the terminal now. Not while in the background (netmiked &): reading would stop it.
	bool inForeground() { return ::tcgetpgrp(STDIN_FILENO) == ::getpgrp(); }

	/// signals: a signalfd for the stop signals. keyboard: Enter calls showPairing.
	int run(netmike::Settings const& settings, std::string const& code, bool verbose, int signals, bool keyboard,
	  std::function<void()> const& showPairing) {
		netmike::HubOptions opt;
		opt.pairingCode = code;
		opt.initialSlots = settings.mics;
		opt.manualPeers = settings.peers;
		opt.mdns = settings.mdns;
		opt.scanFallback = settings.scan;
		opt.audioBufferMs = settings.bufferMs;
		// Without --verbose, only what a person needs: the handshakes and statistics would push the QR code off the screen
		opt.logWithLevel = [verbose](netmike::LogLevel level, std::string const& line) {
			if (verbose || level != netmike::LogLevel::Detail) print(line);
		};
		opt.onPlayer = [](std::size_t slot, std::string const& name, bool joined) {
			print("Net Mike " + std::to_string(slot + 1) + ": \"" + name + (joined ? "\" joined" : "\" left"));
		};
		rtc::InitLogger(verbose ? rtc::LogLevel::Info : rtc::LogLevel::Error, [](rtc::LogLevel, std::string line) { print("[rtc] " + line); });

		netmike::Hub hub(opt);
		for (std::size_t i = 0; i < settings.mics; ++i) hub.setMode(i, netmike::SendMode::Audio);
		float const gain = static_cast<float>(std::pow(10.0, settings.gainDb / 20.0));
		auto const fill = [&hub, gain](std::size_t mic, float* out, std::size_t frames) {
			hub.readAudio(mic, out, frames);
			amplify(out, frames, gain);
		};
		std::unique_ptr<netmike::PipeWireMics> mics;  // Goes before the hub, which fill uses
		std::string lastError;
		while (true) {
			if (mics && mics->lost()) {
				mics.reset();
				print("The connection to PipeWire is lost; trying again");
			}
			if (!mics) {
				try {
					mics = std::make_unique<netmike::PipeWireMics>(settings.mics, fill, print);
					print("Microphones added to PipeWire: " + std::to_string(settings.mics));
					lastError.clear();
				} catch (std::exception const& e) {
					if (lastError.empty()) print(std::string("No microphones yet: ") + e.what() + "; trying again every second. "
					  "netmiked needs PipeWire as the sound server: PulseAudio alone, or ALSA alone, will not do");
					else if (lastError != e.what()) print(std::string("No microphones yet: ") + e.what() + "; trying again every second");
					lastError = e.what();
				}
			}
			// A second, or until a stop signal or Enter
			bool const keys = keyboard && inForeground();
			pollfd ready[2] = {{signals, POLLIN, 0}, {STDIN_FILENO, POLLIN, 0}};
			if (::poll(ready, keys ? 2 : 1, 1000) <= 0) continue;
			if (ready[0].revents & POLLIN) {
				signalfd_siginfo info{};
				if (::read(signals, &info, sizeof info) == static_cast<ssize_t>(sizeof info)) {
					print(std::string("Stopping: ") + ::strsignal(static_cast<int>(info.ssi_signo)));
					return 0;
				}
			}
			if (keys && ready[1].revents) {
				char typed[256];
				ssize_t const got = ::read(STDIN_FILENO, typed, sizeof typed);
				if (got > 0 && std::memchr(typed, '\n', static_cast<std::size_t>(got))) showPairing();
				// End of input (Ctrl-D), or the terminal is unusable: stop reading it. EIO: put in the background meanwhile.
				if (got == 0 || (got < 0 && errno != EINTR && errno != EAGAIN && errno != EIO)) keyboard = false;
			}
		}
	}
}

int main(int argc, char** argv) try {
	bool pair = false, newCode = false, verbose = false;
	std::string config;
	std::vector<std::pair<std::string, std::string>> given;
	for (int i = 1; i < argc; ++i) {
		std::string const arg = argv[i];
		if (arg == "-h" || arg == "--help") { usage(argv[0]); return 0; }
		else if (arg == "--pair") pair = true;
		else if (arg == "--new-code") newCode = true;
		else if (arg == "--verbose") verbose = true;
		else if (arg.rfind("--", 0) != 0) { std::cerr << "Unknown option " << arg << " (--help lists them)\n"; return kExitUsage; }
		else if (i + 1 >= argc) { std::cerr << arg << " is unknown, or needs a value (--help lists the options)\n"; return kExitUsage; }
		else if (arg == "--config") config = argv[++i];
		else given.emplace_back(arg.substr(2), argv[++i]);
	}

	netmike::Settings settings;
	try {
		if (!config.empty()) settings.load(config);
		else if (std::string const path = netmike::defaultConfigPath(); std::filesystem::exists(path)) settings.load(path);
		for (auto const& [key, value]: given) settings.set(key, value);
	} catch (std::exception const& e) {
		std::cerr << "netmiked: " << e.what() << "\n";
		return kExitUsage;
	}
	if (settings.name.empty()) {
		char host[256] = {};
		if (::gethostname(host, sizeof host - 1) == 0) settings.name = host;
	}
	settings.name = netmike::sanitiseName(settings.name, 40);

	RunLock const lock;
	auto code = newCode ? std::nullopt : netmike::loadPairingCode();
	if (!code) {
		code = netmike::generatePairingCode();
		netmike::savePairingCode(*code);
	}
	if (pair || newCode) {
		printPairing(*code, settings.name);
		if (!lock.held() && newCode) std::cout << "netmiked is running with the old code: restart it (systemctl --user restart netmiked).\n";
		if (lock.held()) std::cout << "netmiked is not running: phones connect once it is.\n";
		return 0;
	}
	if (!lock.held()) { std::cerr << "netmiked is already running (netmiked --pair shows its pairing QR code)\n"; return kExitUsage; }

	// Read from a signalfd. Blocked before there are other threads, which inherit it.
	sigset_t stopSignals;
	sigemptyset(&stopSignals);
	sigaddset(&stopSignals, SIGINT);
	sigaddset(&stopSignals, SIGTERM);
	::pthread_sigmask(SIG_BLOCK, &stopSignals, nullptr);
	int const signals = ::signalfd(-1, &stopSignals, SFD_CLOEXEC);
	if (signals < 0) throw std::runtime_error(std::string("signalfd: ") + std::strerror(errno));

	print(std::string("Net Mike Daemon ") + netmike::version());
	// Not into a log, where others may read it. In a terminal the log pushes it up and off the screen: Enter shows it again.
	bool const terminal = ::isatty(STDOUT_FILENO), keyboard = terminal && ::isatty(STDIN_FILENO);
	if (keyboard) std::signal(SIGTTIN, SIG_IGN);  // Reading the terminal from the background fails (EIO) instead of stopping netmiked
	auto const showPairing = [&] { printPairing(*code, settings.name, keyboard); };
	if (terminal) showPairing();
	else print("netmiked --pair shows the pairing QR code");
	int const result = run(settings, *code, verbose, signals, keyboard, showPairing);
	::close(signals);
	rtc::Cleanup().wait_for(std::chrono::seconds(2));
	return result;
} catch (std::exception const& e) {
	std::cerr << "netmiked: " << e.what() << "\n";
	return kExitFailure;
}
