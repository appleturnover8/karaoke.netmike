// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#include "pairing_qr.hh"

#include <qrcodegen.hpp>

#include <fcntl.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <thread>
#include <vector>

extern char** environ;

namespace netmike {

namespace {
	constexpr int kModulePx = 10;    // Pixels per QR module: large enough to scan off a monitor from a distance
	constexpr int kQuietZone = 4;    // Modules of white border, as the QR specification requires

	// ---- A minimal PNG writer: 1-bit greyscale, stored (uncompressed) deflate. No libpng or zlib needed. ----

	std::uint32_t crc32(std::uint8_t const* data, std::size_t n, std::uint32_t crc = 0) {
		static std::array<std::uint32_t, 256> const table = [] {
			std::array<std::uint32_t, 256> t{};
			for (std::uint32_t i = 0; i < 256; ++i) {
				std::uint32_t c = i;
				for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
				t[i] = c;
			}
			return t;
		}();
		crc = ~crc;
		for (std::size_t i = 0; i < n; ++i) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
		return ~crc;
	}

	void putU32BE(std::vector<std::uint8_t>& out, std::uint32_t v) {
		for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<std::uint8_t>(v >> shift));
	}

	void chunk(std::vector<std::uint8_t>& png, char const* type, std::vector<std::uint8_t> const& data) {
		putU32BE(png, static_cast<std::uint32_t>(data.size()));
		std::size_t start = png.size();
		png.insert(png.end(), type, type + 4);
		png.insert(png.end(), data.begin(), data.end());
		putU32BE(png, crc32(png.data() + start, png.size() - start));
	}

	/// A 1-bit image, dark or light per pixel.
	struct Canvas {
		int width = 0, height = 0;
		std::vector<std::uint8_t> dark;
		Canvas(int w, int h): width(w), height(h), dark(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0) {}
		void fill(int x, int y, int w, int h) {
			for (int yy = std::max(0, y); yy < std::min(height, y + h); ++yy)
				for (int xx = std::max(0, x); xx < std::min(width, x + w); ++xx)
					dark[static_cast<std::size_t>(yy) * static_cast<std::size_t>(width) + static_cast<std::size_t>(xx)] = 1;
		}
	};

	// ---- A 5x7 pixel font for what the caption needs: pairing codes (Crockford base32, grouped with '-') ----

	constexpr int kGlyphW = 5, kGlyphH = 7, kAdvance = 6, kLineGap = 3;  // In font pixels

	/// Rows of the glyph, top first; '#' is dark. nullptr for characters the font lacks (drawn as a space).
	char const* const* glyph(char c) {
		static std::array<std::pair<char, std::array<char const*, kGlyphH>>, 34> const font{{
			{'0', {" ### ", "#   #", "#  ##", "# # #", "##  #", "#   #", " ### "}},
			{'1', {"  #  ", " ##  ", "  #  ", "  #  ", "  #  ", "  #  ", " ### "}},
			{'2', {" ### ", "#   #", "    #", "   # ", "  #  ", " #   ", "#####"}},
			{'3', {"#####", "   # ", "  #  ", "   # ", "    #", "#   #", " ### "}},
			{'4', {"   # ", "  ## ", " # # ", "#  # ", "#####", "   # ", "   # "}},
			{'5', {"#####", "#    ", "#### ", "    #", "    #", "#   #", " ### "}},
			{'6', {"  ## ", " #   ", "#    ", "#### ", "#   #", "#   #", " ### "}},
			{'7', {"#####", "    #", "   # ", "  #  ", " #   ", " #   ", " #   "}},
			{'8', {" ### ", "#   #", "#   #", " ### ", "#   #", "#   #", " ### "}},
			{'9', {" ### ", "#   #", "#   #", " ####", "    #", "   # ", " ##  "}},
			{'A', {" ### ", "#   #", "#   #", "#####", "#   #", "#   #", "#   #"}},
			{'B', {"#### ", "#   #", "#   #", "#### ", "#   #", "#   #", "#### "}},
			{'C', {" ### ", "#   #", "#    ", "#    ", "#    ", "#   #", " ### "}},
			{'D', {"#### ", "#   #", "#   #", "#   #", "#   #", "#   #", "#### "}},
			{'E', {"#####", "#    ", "#    ", "#### ", "#    ", "#    ", "#####"}},
			{'F', {"#####", "#    ", "#    ", "#### ", "#    ", "#    ", "#    "}},
			{'G', {" ### ", "#   #", "#    ", "# ###", "#   #", "#   #", " ####"}},
			{'H', {"#   #", "#   #", "#   #", "#####", "#   #", "#   #", "#   #"}},
			{'J', {"  ###", "   # ", "   # ", "   # ", "   # ", "#  # ", " ##  "}},
			{'K', {"#   #", "#  # ", "# #  ", "##   ", "# #  ", "#  # ", "#   #"}},
			{'M', {"#   #", "## ##", "# # #", "# # #", "#   #", "#   #", "#   #"}},
			{'N', {"#   #", "#   #", "##  #", "# # #", "#  ##", "#   #", "#   #"}},
			{'P', {"#### ", "#   #", "#   #", "#### ", "#    ", "#    ", "#    "}},
			{'Q', {" ### ", "#   #", "#   #", "#   #", "# # #", "#  # ", " ## #"}},
			{'R', {"#### ", "#   #", "#   #", "#### ", "# #  ", "#  # ", "#   #"}},
			{'S', {" ####", "#    ", "#    ", " ### ", "    #", "    #", "#### "}},
			{'T', {"#####", "  #  ", "  #  ", "  #  ", "  #  ", "  #  ", "  #  "}},
			{'V', {"#   #", "#   #", "#   #", "#   #", "#   #", " # # ", "  #  "}},
			{'W', {"#   #", "#   #", "#   #", "# # #", "# # #", "# # #", " # # "}},
			{'X', {"#   #", "#   #", " # # ", "  #  ", " # # ", "#   #", "#   #"}},
			{'Y', {"#   #", "#   #", " # # ", "  #  ", "  #  ", "  #  ", "  #  "}},
			{'Z', {"#####", "    #", "   # ", "  #  ", " #   ", "#    ", "#####"}},
			{'-', {"     ", "     ", "     ", "#####", "     ", "     ", "     "}},
			{' ', {"     ", "     ", "     ", "     ", "     ", "     ", "     "}},
		}};
		for (auto const& [ch, rows]: font) if (ch == c) return rows.data();
		return nullptr;
	}

	int textWidth(std::string const& line, int scale) {
		return line.empty() ? 0 : (static_cast<int>(line.size()) * kAdvance - (kAdvance - kGlyphW)) * scale;
	}

	void drawText(Canvas& canvas, std::string const& line, int x, int y, int scale) {
		for (char c: line) {
			if (char const* const* rows = glyph(c)) {
				for (int r = 0; r < kGlyphH; ++r)
					for (int col = 0; col < kGlyphW; ++col)
						if (rows[r][col] == '#') canvas.fill(x + col * scale, y + r * scale, scale, scale);
			}
			x += kAdvance * scale;
		}
	}

	/// Splits caption at '-' or ' ' so each line fits maxWidth, keeping the separator at the end of a line.
	std::vector<std::string> wrap(std::string const& caption, int scale, int maxWidth) {
		std::vector<std::string> lines{""};
		std::size_t pos = 0;
		while (pos < caption.size()) {
			std::size_t end = caption.find_first_of("- ", pos);
			end = end == std::string::npos ? caption.size() : end + 1;
			std::string word = caption.substr(pos, end - pos);
			if (!lines.back().empty() && textWidth(lines.back() + word, scale) > maxWidth) lines.emplace_back();
			lines.back() += word;
			pos = end;
		}
		for (auto& line: lines) while (!line.empty() && line.back() == ' ') line.pop_back();
		return lines;
	}

	/// The QR code of text, with caption (e.g. the code for typing by hand) under it in large print.
	Canvas render(std::string const& text, std::string const& caption) {
		auto qr = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
		int const qrPx = (qr.getSize() + 2 * kQuietZone) * kModulePx;
		int const margin = kQuietZone * kModulePx;
		int scale = 4;  // Font pixel size; smaller if even one group does not fit
		while (scale > 1 && textWidth(caption.substr(0, caption.find('-') + 1), scale) > qrPx - 2 * margin) --scale;
		auto lines = caption.empty() ? std::vector<std::string>{} : wrap(caption, scale, qrPx - 2 * margin);
		int const lineH = (kGlyphH + kLineGap) * scale;
		int const textH = lines.empty() ? 0 : static_cast<int>(lines.size()) * lineH - kLineGap * scale + margin;
		Canvas canvas(qrPx, qrPx + textH);  // The text starts below the QR code's whole quiet zone
		for (int my = 0; my < qr.getSize(); ++my)
			for (int mx = 0; mx < qr.getSize(); ++mx)
				if (qr.getModule(mx, my)) canvas.fill((mx + kQuietZone) * kModulePx, (my + kQuietZone) * kModulePx, kModulePx, kModulePx);
		int y = qrPx;
		for (auto const& line: lines) {
			drawText(canvas, line, (qrPx - textWidth(line, scale)) / 2, y, scale);
			y += lineH;
		}
		return canvas;
	}

	std::vector<std::uint8_t> encodePng(Canvas const& canvas) {
		auto const w = static_cast<std::size_t>(canvas.width), h = static_cast<std::size_t>(canvas.height);
		std::size_t const rowBytes = 1 + (w + 7) / 8;  // Filter type byte, then 8 pixels per byte; 1 = white
		std::vector<std::uint8_t> raw(rowBytes * h, 0);
		for (std::size_t y = 0; y < h; ++y) {
			std::uint8_t* row = &raw[y * rowBytes];
			for (std::size_t x = 0; x < w; ++x)
				if (!canvas.dark[y * w + x]) row[1 + x / 8] = static_cast<std::uint8_t>(row[1 + x / 8] | (0x80 >> (x % 8)));
		}
		// zlib stream of stored deflate blocks (at most 65535 bytes each), then the Adler-32 of the raw data
		std::vector<std::uint8_t> z{0x78, 0x01};
		std::uint32_t a = 1, b = 0;
		for (std::uint8_t v: raw) { a = (a + v) % 65521; b = (b + a) % 65521; }
		for (std::size_t pos = 0; pos < raw.size();) {
			std::size_t n = std::min<std::size_t>(65535, raw.size() - pos);
			bool last = pos + n == raw.size();
			z.push_back(last ? 1 : 0);
			z.push_back(static_cast<std::uint8_t>(n & 0xFF));
			z.push_back(static_cast<std::uint8_t>(n >> 8));
			z.push_back(static_cast<std::uint8_t>(~n & 0xFF));
			z.push_back(static_cast<std::uint8_t>((~n >> 8) & 0xFF));
			z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(pos), raw.begin() + static_cast<std::ptrdiff_t>(pos + n));
			pos += n;
		}
		putU32BE(z, (b << 16) | a);

		std::vector<std::uint8_t> png{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
		std::vector<std::uint8_t> ihdr;
		putU32BE(ihdr, static_cast<std::uint32_t>(w));
		putU32BE(ihdr, static_cast<std::uint32_t>(h));
		ihdr.insert(ihdr.end(), {1, 0, 0, 0, 0});  // Bit depth 1, greyscale, deflate, no filtering, no interlace
		chunk(png, "IHDR", ihdr);
		chunk(png, "IDAT", z);
		chunk(png, "IEND", {});
		return png;
	}

	/// A new file in the temporary directory, readable only by this user: the QR code holds the pairing secret.
	std::string writeTempPng(std::vector<std::uint8_t> const& data) {
		char const* dir = std::getenv("TMPDIR");
		std::string path = std::string(dir && *dir ? dir : "/tmp") + "/netmike-pairing-XXXXXX.png";
		int fd = mkstemps(path.data(), 4);  // Creates it with mode 0600, failing rather than reusing a name
		if (fd < 0) throw std::runtime_error("cannot create " + path + ": " + std::strerror(errno));
		std::size_t done = 0;
		while (done < data.size()) {
			ssize_t n = ::write(fd, data.data() + done, data.size() - done);
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) {
				int err = errno;
				::close(fd);
				::unlink(path.c_str());
				throw std::runtime_error("cannot write " + path + ": " + std::strerror(err));
			}
			done += static_cast<std::size_t>(n);
		}
		if (::close(fd) != 0) throw std::runtime_error("cannot write " + path + ": " + std::strerror(errno));
		return path;
	}

	/// Starts the desktop's opener on path, detached from the terminal (its output would wreck the curses screen).
	void openDetached(std::string const& path) {
#ifdef __APPLE__
		char const* opener = "open";
#else
		char const* opener = "xdg-open";
#endif
		posix_spawn_file_actions_t files;
		posix_spawn_file_actions_init(&files);
		posix_spawn_file_actions_addopen(&files, 0, "/dev/null", O_RDONLY, 0);
		posix_spawn_file_actions_addopen(&files, 1, "/dev/null", O_WRONLY, 0);
		posix_spawn_file_actions_addopen(&files, 2, "/dev/null", O_WRONLY, 0);
		posix_spawnattr_t attr;
		posix_spawnattr_init(&attr);
#ifdef POSIX_SPAWN_SETSID
		posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID);  // Its own session: Ctrl+C in testhub must not reach it
#endif
		std::string arg = path;
		char* argv[] = {const_cast<char*>(opener), arg.data(), nullptr};
		pid_t pid = 0;
		int rc = posix_spawnp(&pid, opener, &files, &attr, argv, environ);
		posix_spawnattr_destroy(&attr);
		posix_spawn_file_actions_destroy(&files);
		if (rc != 0) throw std::runtime_error(std::string("cannot run ") + opener + ": " + std::strerror(rc));
		// Reap it whenever it exits (xdg-open may wait for the viewer), so it does not linger as a zombie
		std::thread([pid] { int status; while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {} }).detach();
	}
}

PairingQr::PairingQr(std::string text, std::string caption): m_text(std::move(text)), m_caption(std::move(caption)) {}

PairingQr::~PairingQr() {
	if (!m_path.empty()) ::unlink(m_path.c_str());
}

std::string PairingQr::show() {
	try {
		struct stat st;
		if (m_path.empty() || ::stat(m_path.c_str(), &st) != 0) m_path = writeTempPng(encodePng(render(m_text, m_caption)));
	} catch (std::exception const& e) {
		return std::string("Pairing QR code not written: ") + e.what();
	}
	try {
		openDetached(m_path);
	} catch (std::exception const& e) {
		return "Pairing QR code is in " + m_path + " (" + e.what() + ")";
	}
	return "Pairing QR code opened from " + m_path;
}

}  // namespace netmike
