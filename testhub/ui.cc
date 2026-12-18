// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#include "ui.hh"

#include "audio_out.hh"
#include "hub.hh"
#include "piano.hh"

#define NCURSES_WIDECHAR 1
#include <curses.h>
#include <langinfo.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <csignal>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

using namespace netmike;

namespace {
	volatile std::sig_atomic_t g_quit = 0;
	void onSignal(int) { g_quit = 1; }

	constexpr int kBoxHeight = 9;              // Border, two info lines, five graph rows, border
	constexpr int kGraphRows = kBoxHeight - 4;
	constexpr std::int64_t kColumnUs = 30'000;  // Time covered by one graph column
	constexpr int kPairMenu = 1, kPairMenuHot = 2, kPairDim = 3, kPairPitch = 4, kPairAudio = 5, kPairMuted = 6, kPairTheirs = 7, kPairIdle = 8, kPairColourBase = 10;

	struct Menu {
		char const* title;
		std::vector<char const*> items;
		int x = 0;  // Column of the title, filled in when drawn
	};

	enum class Action { None, Exit, AddRemove, PairingQr, ScanNow, AllPitch, AllAudio, AllIdle, Speakers, Piano };
	constexpr std::int64_t kNoticeUs = 8'000'000;  // How long a notice replaces the status bar

	struct State {
		bool utf8 = false;
		std::vector<Menu> menus{{"File", {"Exit"}}, {"Microphones", {"Add/Remove", "Pairing QR code", "Scan network now"}},
		  {"Audio", {"Everyone: Pitch Data", "Everyone: Voice", "Everyone: Idle", "Speakers on/off", "Piano on/off"}}};
		int openMenu = -1;
		int item = 0;
		bool dialog = false;
		int dialogValue = 0;
		std::map<std::size_t, std::pair<double, double>> range;  // Per slot: displayed note range, smoothed
		std::string notice;          // Replaces the status bar until noticeUntilUs
		std::int64_t noticeUntilUs = 0;
		struct Button { int y, x0, x1; std::size_t slot; SendMode mode; };
		std::vector<Button> buttons;  // The mode buttons as last drawn, for mouse clicks
	};

	/// A mode as the phone app and these buttons name it
	char const* modeName(SendMode mode) {
		return mode == SendMode::Audio ? "Voice" : mode == SendMode::Idle ? "Idle" : "Pitch Data";
	}
	int modePair(SendMode mode) {
		return mode == SendMode::Audio ? kPairAudio : mode == SendMode::Idle ? kPairIdle : kPairPitch;
	}

	// ---- Text helpers ----

	/// Draws at most maxCols code points (one column each: good enough for a monitor).
	void put(int y, int x, std::string const& s, int maxCols) {
		if (maxCols <= 0 || y < 0 || y >= LINES || x >= COLS) return;
		maxCols = std::min(maxCols, COLS - x);
		std::size_t end = 0;
		for (int cols = 0; end < s.size() && cols < maxCols; ++cols) {
			++end;
			while (end < s.size() && (static_cast<unsigned char>(s[end]) & 0xC0) == 0x80) ++end;
		}
		mvaddnstr(y, x, s.c_str(), static_cast<int>(end));
	}

	/// As put(), with text in [ and ] in another colour: the hub puts what a phone (or something posing as one) sent
	/// so (quoteForeign), and it must not be taken for the hub's own words
	void putMarked(int y, int x, std::string const& s, int maxCols) {
		put(y, x, s, maxCols);
		if (!has_colors() || maxCols <= 0 || y < 0 || y >= LINES || x >= COLS) return;
		int col = 0;
		std::size_t open = std::string::npos;
		for (std::size_t i = 0; i < s.size(); ++i) {
			if ((static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) continue;  // A code point's later bytes
			if (s[i] == '[') open = i;
			if (s[i] == ']' && open != std::string::npos) {
				// Over what put() drew, in the other colour; as far as it reached
				int const startCol = col - static_cast<int>(std::count_if(s.begin() + static_cast<long>(open), s.begin() + static_cast<long>(i),
				  [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
				attron(COLOR_PAIR(kPairTheirs));
				put(y, x + startCol, s.substr(open, i + 1 - open), maxCols - startCol);
				attroff(COLOR_PAIR(kPairTheirs));
				open = std::string::npos;
			}
			++col;
		}
	}
	int textCols(std::string const& s) {
		return static_cast<int>(std::count_if(s.begin(), s.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
	}

	std::string fmt(char const* format, double v) {
		char buf[64];
		std::snprintf(buf, sizeof buf, format, v);
		return buf;
	}

	double midiOf(double freq) { return 69.0 + 12.0 * std::log2(freq / 440.0); }

	std::string noteName(double freq) {
		static char const* names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
		double midi = midiOf(freq);
		int n = static_cast<int>(std::lround(midi));
		int cents = static_cast<int>(std::lround((midi - n) * 100.0));
		char buf[32];
		std::snprintf(buf, sizeof buf, "%s%d %+dc", names[((n % 12) + 12) % 12], n / 12 - 1, cents);
		return buf;
	}

	std::string noteOnly(double midi) {
		static char const* names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
		int n = static_cast<int>(std::lround(midi));
		return std::string(names[((n % 12) + 12) % 12]) + std::to_string(n / 12 - 1);
	}

	// ---- Colours ----

	void initColours() {
		if (!has_colors()) return;
		start_color();
		use_default_colors();
		init_pair(kPairMenu, COLOR_BLACK, COLOR_CYAN);
		init_pair(kPairMenuHot, COLOR_WHITE, COLOR_BLUE);
		init_pair(kPairDim, COLORS >= 256 ? 244 : COLOR_WHITE, -1);
		init_pair(kPairPitch, COLOR_BLACK, COLOR_GREEN);
		init_pair(kPairAudio, COLOR_WHITE, COLOR_RED);
		init_pair(kPairMuted, COLOR_BLACK, COLOR_YELLOW);
		init_pair(kPairTheirs, COLOR_YELLOW, -1);
		init_pair(kPairIdle, COLOR_BLACK, COLOR_WHITE);
	}

	/// The terminal colour nearest to 0xRRGGBB: from xterm's 256 (its colour cube and grey ramp), or from the 8 basic
	/// ones. Near-black is lifted to a dark grey so that it shows on a dark background.
	short terminalColour(std::uint32_t rgb) {
		int const r = rgb >> 16 & 0xFF, g = rgb >> 8 & 0xFF, b = rgb & 0xFF;
		if (std::max({r, g, b}) < 48) return COLORS >= 256 ? 240 : COLOR_WHITE;
		short best = COLOR_WHITE;
		int bestDistance = 1 << 30;
		auto consider = [&](int index, int r2, int g2, int b2) {
			// Weighted like the eye: green counts most
			int d = 2 * (r - r2) * (r - r2) + 4 * (g - g2) * (g - g2) + 3 * (b - b2) * (b - b2);
			if (d < bestDistance) { bestDistance = d; best = static_cast<short>(index); }
		};
		if (COLORS >= 256) {
			static int const level[] = {0, 95, 135, 175, 215, 255};
			for (int i = 0; i < 216; ++i) consider(16 + i, level[i / 36], level[i / 6 % 6], level[i % 6]);
			for (int i = 0; i < 24; ++i) consider(232 + i, 8 + 10 * i, 8 + 10 * i, 8 + 10 * i);
		} else {
			// xterm's: red, green, yellow, blue, magenta, cyan, white (not black, the background)
			static int const basic[][3] = {
				{205, 0, 0}, {0, 205, 0}, {205, 205, 0}, {0, 0, 238}, {205, 0, 205}, {0, 205, 205}, {229, 229, 229}};
			for (int i = 0; i < 7; ++i) consider(COLOR_RED + i, basic[i][0], basic[i][1], basic[i][2]);
		}
		return best;
	}

	/// The colour pair for drawing in a Net Mike colour ("#rrggbb"), made the first time it is needed; 0 for none.
	int colourPair(std::string const& text) {
		static std::map<short, int> pairs;  // Terminal colour -> pair
		auto const rgb = parseColour(text);
		if (!rgb || !has_colors()) return 0;
		short const terminal = terminalColour(*rgb);
		if (auto it = pairs.find(terminal); it != pairs.end()) return it->second;
		int const pair = kPairColourBase + static_cast<int>(pairs.size());
		if (pair >= COLOR_PAIRS) return 0;
		init_pair(static_cast<short>(pair), terminal, -1);
		return pairs[terminal] = pair;
	}

	// ---- Slot boxes ----

	void drawGraph(State& st, SlotView const& slot, int top, int left, int width, std::int64_t now) {
		if (width <= 0) return;
		// One voiced pitch per column (the latest in it); the newest column is at the right edge.
		std::vector<double> column(static_cast<std::size_t>(width), std::nan(""));
		std::int64_t const span = kColumnUs * width;
		for (PitchPoint const& p: slot.history) {
			std::int64_t age = std::max<std::int64_t>(0, now - p.hubUs);
			if (age >= span || p.freq <= 0.0f) continue;
			int col = width - 1 - static_cast<int>(age / kColumnUs);
			column[static_cast<std::size_t>(col)] = midiOf(p.freq);
		}
		// Note range: grow at once to fit, shrink slowly, never narrower than an octave
		double lo = 1e9, hi = -1e9;
		for (double m: column) if (!std::isnan(m)) { lo = std::min(lo, m); hi = std::max(hi, m); }
		auto& range = st.range[slot.index];
		if (range.first == 0.0 && range.second == 0.0) range = {57.0, 69.0};  // A3..A4 until there is data
		if (hi >= lo) {
			double mid = (lo + hi) / 2.0;
			lo = std::min(lo - 1.0, mid - 6.0);
			hi = std::max(hi + 1.0, mid + 6.0);
			range.first = lo < range.first ? lo : range.first + 0.05 * (lo - range.first);
			range.second = hi > range.second ? hi : range.second + 0.05 * (hi - range.second);
		}
		double const rlo = range.first, rhi = range.second;
		int const levels = st.utf8 ? kGraphRows * 2 : kGraphRows;
		int pair = colourPair(slot.colour);
		if (pair) attron(COLOR_PAIR(pair) | A_BOLD);
		for (int x = 0; x < width; ++x) {
			double m = column[static_cast<std::size_t>(x)];
			if (std::isnan(m)) continue;
			int level = std::clamp(static_cast<int>(std::lround((m - rlo) / (rhi - rlo) * (levels - 1))), 0, levels - 1);
			if (st.utf8) {
				int row = kGraphRows - 1 - level / 2;
				put(top + row, left + x, level % 2 ? "▀" : "▄", 1);  // Upper or lower half block
			} else {
				put(top + kGraphRows - 1 - level, left + x, "*", 1);
			}
		}
		if (pair) attroff(COLOR_PAIR(pair) | A_BOLD);
		// Range labels at the left edge, dim
		attron(COLOR_PAIR(kPairDim));
		put(top, left, noteOnly(rhi), 4);
		put(top + kGraphRows - 1, left, noteOnly(rlo), 4);
		attroff(COLOR_PAIR(kPairDim));
	}

	void drawSlot(State& st, SlotView const& slot, int y, std::int64_t now) {
		int const w = COLS;
		int const pair = slot.state == SlotState::Connected ? colourPair(slot.colour) : 0;
		if (pair) attron(COLOR_PAIR(pair));
		if (st.utf8) {
			// Rounded box drawing characters
			std::string horiz;
			for (int i = 0; i < w - 2; ++i) horiz += "─";
			put(y, 0, "╭" + horiz + "╮", w);
			put(y + kBoxHeight - 1, 0, "╰" + horiz + "╯", w);
			for (int r = 1; r < kBoxHeight - 1; ++r) { put(y + r, 0, "│", 1); put(y + r, w - 1, "│", 1); }
		} else {
			mvhline(y, 1, ACS_HLINE, w - 2);
			mvhline(y + kBoxHeight - 1, 1, ACS_HLINE, w - 2);
			mvvline(y + 1, 0, ACS_VLINE, kBoxHeight - 2);
			mvvline(y + 1, w - 1, ACS_VLINE, kBoxHeight - 2);
			mvaddch(y, 0, ACS_ULCORNER); mvaddch(y, w - 1, ACS_URCORNER);
			mvaddch(y + kBoxHeight - 1, 0, ACS_LLCORNER); mvaddch(y + kBoxHeight - 1, w - 1, ACS_LRCORNER);
		}
		if (pair) attroff(COLOR_PAIR(pair));
		attron(A_BOLD);
		std::string title = " Net Mike " + std::to_string(slot.index + 1) + " ";
		put(y, 2, title, w - 4);
		// What the phone is sending, as a tag in the border (the same words as the phone shows); "->" while it has not
		// yet done what was asked
		std::string tag;
		int tagPair = 0;
		if (slot.state == SlotState::Connected && slot.sending) {
			if (slot.muted) { tag = " Off (muted) "; tagPair = kPairMuted; }
			else {
				tag = *slot.sending == SendMode::Idle ? std::string(" Idle ") : std::string(" Sending ") + modeName(*slot.sending) + " ";
				tagPair = modePair(*slot.sending);
			}
			if (!slot.muted && *slot.sending != slot.requested) tag += std::string("-> ") + modeName(slot.requested) + " ";
		}
		// Mode buttons at the right of the border; the one asked for is lit
		int bx = w - 2;
		for (SendMode mode: {SendMode::Idle, SendMode::Audio, SendMode::Pitch}) {
			std::string label = std::string("[ ") + modeName(mode) + " ]";
			bx -= textCols(label);
			if (bx < 2 + textCols(title) + textCols(tag) + 2) break;  // No room
			bool lit = slot.requested == mode;
			int p = lit ? modePair(mode) : kPairMenu;
			attron(COLOR_PAIR(p));
			put(y, bx, label, textCols(label));
			attroff(COLOR_PAIR(p));
			st.buttons.push_back({y, bx, bx + textCols(label), slot.index, mode});
			bx -= 1;
		}
		if (!tag.empty()) {
			if (tagPair) attron(COLOR_PAIR(tagPair));
			put(y, 2 + textCols(title) + 1, tag, std::max(0, bx - 3 - textCols(title)));
			if (tagPair) attroff(COLOR_PAIR(tagPair));
		}
		attroff(A_BOLD);

		int const inner = w - 4;
		// Line 1: status, and link quality on the right
		std::string right;
		if (slot.state == SlotState::Connected) {
			if (slot.rttMs) right += "rtt " + fmt("%.1f", *slot.rttMs) + " ms  ";
			if (slot.ageMs) right += "age " + fmt("%.0f", *slot.ageMs) + " ms  ";
			right += "lost " + std::to_string(slot.lost) + "/" + std::to_string(slot.frames + slot.lost);
		}
		put(y + 1, 2, "Status: ", inner);
		attron(A_BOLD);
		putMarked(y + 1, 10, slot.status, inner - 8 - textCols(right) - 2);
		attroff(A_BOLD);
		if (!right.empty() && textCols(right) < inner - 20) put(y + 1, 2 + inner - textCols(right), right, textCols(right));

		// Line 2: player, colour, last pitch
		int x = 2;
		put(y + 2, x, "Player: ", inner);
		x += 8;
		std::string name = slot.playerName.empty() ? "-" : slot.playerName;
		attron(A_BOLD);
		put(y + 2, x, name, 24);
		attroff(A_BOLD);
		x += std::min(24, textCols(name)) + 3;
		put(y + 2, x, "Colour: ", w - x - 2);
		x += 8;
		if (!slot.colour.empty()) {
			int p = colourPair(slot.colour);
			if (p) attron(COLOR_PAIR(p));
			put(y + 2, x, st.utf8 ? "██" : "##", w - x - 2);
			if (p) attroff(COLOR_PAIR(p));
			x += 3;
		}
		std::string const colour = slot.colour.empty() ? "-" : slot.colour;
		put(y + 2, x, colour, w - x - 2);
		x += textCols(colour) + 3;
		bool const audioMode = slot.sending == SendMode::Audio && !slot.muted;
		std::string pitch = "-";
		if (audioMode) {
			pitch = (slot.audioDb ? fmt("%.0f dB", *slot.audioDb) : std::string("silent"))
			  + "  packets " + std::to_string(slot.audioPackets) + ", lost " + std::to_string(slot.audioLost);
		} else if (slot.last && slot.sending != SendMode::Idle) {
			pitch = slot.last->freq > 0.0f
			  ? noteName(slot.last->freq) + "  " + fmt("%.1f Hz", slot.last->freq) + "  " + fmt("%.1f dB", slot.last->stableDb)
			  : "no tone";
			if (slot.analyzer) {
				switch (*slot.analyzer) {
				  case PitchAnalyzer::Performous: pitch += "  (Performous)"; break;
				  case PitchAnalyzer::Usdx: pitch += "  (USDX)"; break;
				  case PitchAnalyzer::Vocaluxe: pitch += "  (Vocaluxe)"; break;
				}
			}
		}
		if (x < w - 10) {
			put(y + 2, x, audioMode ? "Audio: " : "Pitch: ", w - x - 2);
			attron(A_BOLD);
			put(y + 2, x + 7, pitch, w - x - 9);
			attroff(A_BOLD);
		}

		drawGraph(st, slot, y + 3, 2, w - 4, now);
	}

	// ---- Menu bar, drop-downs, dialog ----

	void drawMenuBar(State& st) {
		attron(COLOR_PAIR(kPairMenu));
		mvhline(0, 0, ' ', COLS);
		int x = 1;
		for (std::size_t i = 0; i < st.menus.size(); ++i) {
			Menu& m = st.menus[i];
			m.x = x;
			bool open = st.openMenu == static_cast<int>(i);
			if (open) { attroff(COLOR_PAIR(kPairMenu)); attron(COLOR_PAIR(kPairMenuHot)); }
			put(0, x, std::string(" ") + m.title + " ", COLS - x);
			if (open) { attroff(COLOR_PAIR(kPairMenuHot)); attron(COLOR_PAIR(kPairMenu)); }
			attron(A_UNDERLINE);
			put(0, x + 1, std::string(1, m.title[0]), 1);  // Alt+letter hint
			attroff(A_UNDERLINE);
			x += textCols(m.title) + 3;
		}
		std::string title = "Net Mike test hub";
		if (COLS - textCols(title) - 1 > x) put(0, COLS - textCols(title) - 1, title, textCols(title));
		attroff(COLOR_PAIR(kPairMenu));
	}

	int menuWidth(Menu const& m) {
		int w = 0;
		for (char const* item: m.items) w = std::max(w, textCols(item));
		return w + 4;
	}

	void drawDropDown(State& st) {
		if (st.openMenu < 0) return;
		Menu const& m = st.menus[static_cast<std::size_t>(st.openMenu)];
		int w = menuWidth(m);
		int h = static_cast<int>(m.items.size()) + 2;
		WINDOW* win = newwin(h, w, 1, m.x);
		if (!win) return;
		wbkgd(win, COLOR_PAIR(kPairMenu));
		box(win, 0, 0);
		for (std::size_t i = 0; i < m.items.size(); ++i) {
			bool sel = static_cast<int>(i) == st.item;
			if (sel) wattron(win, COLOR_PAIR(kPairMenuHot));
			mvwhline(win, static_cast<int>(i) + 1, 1, ' ', w - 2);
			mvwaddstr(win, static_cast<int>(i) + 1, 2, m.items[i]);
			if (sel) wattroff(win, COLOR_PAIR(kPairMenuHot));
		}
		wnoutrefresh(win);
		delwin(win);
	}

	void drawDialog(State& st) {
		if (!st.dialog) return;
		int const w = std::min(COLS, 52), h = 8;
		WINDOW* win = newwin(h, w, std::max(1, (LINES - h) / 2), std::max(0, (COLS - w) / 2));
		if (!win) return;
		wbkgd(win, COLOR_PAIR(kPairMenu));
		werase(win);
		box(win, 0, 0);
		mvwaddstr(win, 0, 2, " Microphones: Add/Remove ");
		mvwaddstr(win, 2, 3, "Net Mike connections to accept:");
		wattron(win, COLOR_PAIR(kPairMenuHot) | A_BOLD);
		mvwprintw(win, 2, 35, " < %2d > ", st.dialogValue);
		wattroff(win, COLOR_PAIR(kPairMenuHot) | A_BOLD);
		mvwprintw(win, 4, 3, "0 = not accepting.  Maximum %zu.", Hub::kMaxSlots);
		mvwaddstr(win, 5, 3, "Left/Right or digits; Enter = OK, Esc = Cancel");
		wnoutrefresh(win);
		delwin(win);
	}

	void drawStatusBar(State const& st, HubView const& v, std::string const& logPath, AudioOut const& audio, Piano const& piano) {
		if (!st.notice.empty() && nowUs() < st.noticeUntilUs) {
			attron(COLOR_PAIR(kPairMenuHot) | A_BOLD);
			mvhline(LINES - 1, 0, ' ', COLS);
			put(LINES - 1, 1, st.notice, COLS - 1);
			attroff(COLOR_PAIR(kPairMenuHot) | A_BOLD);
			return;
		}
		std::string s = v.slotCount == 0
		  ? " Not accepting Net Mikes"
		  : " Accepting " + std::to_string(v.slotCount) + " Net Mike" + (v.slotCount == 1 ? "" : "s");
		if (v.slotCount > 0) s += " | 1-" + std::to_string(std::min<std::size_t>(v.slotCount, 9)) + ": Pitch Data/Voice/Idle";
		s += audio.ok() ? (audio.enabled() ? " | speakers on" : " | SPEAKERS OFF") : " | no audio output";
		s += piano.enabled() ? ", piano on" : ", piano off";
		s += " | pairing code " + v.pairingCode + " | " + v.discovery + ", " + std::to_string(v.peersKnown) + " found | log " + logPath + " | F10 menu";
		attron(COLOR_PAIR(kPairMenu));
		mvhline(LINES - 1, 0, ' ', COLS);
		put(LINES - 1, 0, s, COLS);
		attroff(COLOR_PAIR(kPairMenu));
	}

	void draw(State& st, HubView const& v, std::string const& logPath, AudioOut const& audio, Piano const& piano) {
		erase();
		st.buttons.clear();
		std::int64_t now = nowUs();
		int const top = 1, bottom = LINES - 1;  // Boxes go in [top, bottom)
		if (v.slotCount == 0) {
			std::string hint = "Not accepting Net Mike connections. Use Microphones > Add/Remove to set how many.";
			attron(COLOR_PAIR(kPairDim));
			put(LINES / 2, std::max(0, (COLS - textCols(hint)) / 2), hint, COLS);
			attroff(COLOR_PAIR(kPairDim));
		}
		int y = top;
		for (SlotView const& slot: v.slots) {
			if (y + kBoxHeight > bottom) break;  // No room: the rest are simply not drawn
			drawSlot(st, slot, y, now);
			y += kBoxHeight;
		}
		drawMenuBar(st);
		drawStatusBar(st, v, logPath, audio, piano);
		wnoutrefresh(stdscr);
		drawDropDown(st);
		drawDialog(st);
		doupdate();
	}

	// ---- Input ----

	Action activate(State& st) {
		Menu const& m = st.menus[static_cast<std::size_t>(st.openMenu)];
		std::string item = m.items[static_cast<std::size_t>(st.item)];
		st.openMenu = -1;
		if (item == "Exit") return Action::Exit;
		if (item == "Add/Remove") return Action::AddRemove;
		if (item == "Pairing QR code") return Action::PairingQr;
		if (item == "Scan network now") return Action::ScanNow;
		if (item == "Everyone: Pitch Data") return Action::AllPitch;
		if (item == "Everyone: Voice") return Action::AllAudio;
		if (item == "Everyone: Idle") return Action::AllIdle;
		if (item == "Speakers on/off") return Action::Speakers;
		if (item == "Piano on/off") return Action::Piano;
		return Action::None;
	}

	void openMenu(State& st, int index) {
		st.openMenu = index;
		st.item = 0;
	}

	/// Switches a slot from pitch to audio, to idle, and back to pitch
	void toggleMode(Hub& hub, HubView const& v, std::size_t index) {
		if (index >= v.slots.size()) return;
		SendMode const now = v.slots[index].requested;
		hub.setMode(index, now == SendMode::Pitch ? SendMode::Audio : now == SendMode::Audio ? SendMode::Idle : SendMode::Pitch);
	}

	Action handleMouse(State& st, Hub& hub, HubView const& v) {
		MEVENT ev;
		if (getmouse(&ev) != OK || !(ev.bstate & (BUTTON1_CLICKED | BUTTON1_PRESSED | BUTTON1_RELEASED))) return Action::None;
		if (ev.bstate & BUTTON1_RELEASED) return Action::None;
		if (ev.y == 0) {
			for (std::size_t i = 0; i < st.menus.size(); ++i) {
				Menu const& m = st.menus[i];
				if (ev.x >= m.x && ev.x < m.x + textCols(m.title) + 2) {
					if (st.openMenu == static_cast<int>(i)) st.openMenu = -1; else openMenu(st, static_cast<int>(i));
					return Action::None;
				}
			}
		}
		if (st.openMenu >= 0) {
			Menu const& m = st.menus[static_cast<std::size_t>(st.openMenu)];
			int row = ev.y - 2;
			if (ev.x > m.x && ev.x < m.x + menuWidth(m) - 1 && row >= 0 && row < static_cast<int>(m.items.size())) {
				st.item = row;
				return activate(st);
			}
			st.openMenu = -1;
			return Action::None;
		}
		for (auto const& b: st.buttons) {
			if (ev.y == b.y && ev.x >= b.x0 && ev.x < b.x1 && b.slot < v.slots.size()) hub.setMode(b.slot, b.mode);
		}
		return Action::None;
	}

	Action handleKey(State& st, Hub& hub, HubView const& v, int ch) {
		if (st.dialog) {
			switch (ch) {
			  case KEY_LEFT: case KEY_DOWN: case '-': st.dialogValue = std::max(0, st.dialogValue - 1); break;
			  case KEY_RIGHT: case KEY_UP: case '+': case '=': st.dialogValue = std::min(static_cast<int>(Hub::kMaxSlots), st.dialogValue + 1); break;
			  case '\n': case '\r': case KEY_ENTER:
				hub.setSlotCount(static_cast<std::size_t>(st.dialogValue));
				st.dialog = false;
				break;
			  case 27: st.dialog = false; break;
			  default:
				if (ch >= '0' && ch <= '9') {
					int typed = st.dialogValue * 10 + (ch - '0');  // Two digits for 10 and 11
					st.dialogValue = typed <= static_cast<int>(Hub::kMaxSlots) ? typed : ch - '0';
				}
			}
			return Action::None;
		}
		if (ch == KEY_MOUSE) return handleMouse(st, hub, v);
		if (ch == KEY_F(10)) {
			if (st.openMenu >= 0) st.openMenu = -1; else openMenu(st, 0);
			return Action::None;
		}
		if (ch == 27) {
			// Alt+letter arrives as Esc followed by the letter
			nodelay(stdscr, TRUE);
			int next = getch();
			timeout(50);
			for (std::size_t i = 0; next != ERR && i < st.menus.size(); ++i) {
				if (std::tolower(next) == std::tolower(st.menus[i].title[0])) { openMenu(st, static_cast<int>(i)); return Action::None; }
			}
			st.openMenu = -1;
			return Action::None;
		}
		if (st.openMenu < 0) {
			if (ch >= '1' && ch <= '9') toggleMode(hub, v, static_cast<std::size_t>(ch - '1'));
			return Action::None;
		}
		Menu const& m = st.menus[static_cast<std::size_t>(st.openMenu)];
		int const menus = static_cast<int>(st.menus.size());
		switch (ch) {
		  case KEY_LEFT: openMenu(st, (st.openMenu + menus - 1) % menus); break;
		  case KEY_RIGHT: openMenu(st, (st.openMenu + 1) % menus); break;
		  case KEY_UP: st.item = (st.item + static_cast<int>(m.items.size()) - 1) % static_cast<int>(m.items.size()); break;
		  case KEY_DOWN: st.item = (st.item + 1) % static_cast<int>(m.items.size()); break;
		  case '\n': case '\r': case KEY_ENTER: return activate(st);
		  default: break;
		}
		return Action::None;
	}
}

int runUi(Hub& hub, std::string const& logPath, std::function<std::string()> const& showPairingQr, std::string const& notice, AudioOut& audio,
  Piano& piano) {
	std::signal(SIGINT, onSignal);
	std::signal(SIGTERM, onSignal);
	State st;
	st.notice = notice;
	st.noticeUntilUs = nowUs() + kNoticeUs;
	std::setlocale(LC_ALL, "");  // Needed for UTF-8 output, and before nl_langinfo
	char const* codeset = nl_langinfo(CODESET);
	st.utf8 = codeset && std::string(codeset) == "UTF-8";
	initscr();
	cbreak();
	noecho();
	keypad(stdscr, TRUE);
	// Accept both cursor-key encodings: some terminals send CSI sequences even in keypad (application) mode
	for (auto [seq, key]: {std::pair{"\033[A", KEY_UP}, {"\033[B", KEY_DOWN}, {"\033[C", KEY_RIGHT}, {"\033[D", KEY_LEFT},
	  {"\033OA", KEY_UP}, {"\033OB", KEY_DOWN}, {"\033OC", KEY_RIGHT}, {"\033OD", KEY_LEFT}})
		define_key(seq, key);
	curs_set(0);
	set_escdelay(25);
	timeout(50);
	mousemask(BUTTON1_CLICKED | BUTTON1_PRESSED | BUTTON1_RELEASED, nullptr);
	mouseinterval(0);
	initColours();

	while (!g_quit) {
		HubView v = hub.view();
		draw(st, v, logPath, audio, piano);
		int ch = getch();
		if (ch == ERR || ch == KEY_RESIZE) continue;
		Action a = handleKey(st, hub, v, ch);
		if (a == Action::Exit) break;
		if (a == Action::AddRemove) {
			st.dialog = true;
			st.dialogValue = static_cast<int>(v.slotCount);
		}
		if (a == Action::PairingQr) {
			st.notice = showPairingQr();
			st.noticeUntilUs = nowUs() + kNoticeUs;
		}
		if (a == Action::ScanNow) {
			hub.scanNow();
			st.notice = "Scanning the network for Net Mikes (fallback for when mDNS finds none); see " + logPath;
			st.noticeUntilUs = nowUs() + kNoticeUs;
		}
		if (a == Action::AllPitch || a == Action::AllAudio || a == Action::AllIdle) {
			SendMode const mode = a == Action::AllAudio ? SendMode::Audio : a == Action::AllIdle ? SendMode::Idle : SendMode::Pitch;
			for (std::size_t i = 0; i < v.slotCount; ++i) hub.setMode(i, mode);
		}
		if (a == Action::Speakers) {
			audio.setEnabled(!audio.enabled());
			st.notice = audio.ok() ? (audio.enabled() ? "Speakers on" : "Speakers off: Voice from phones is not played")
			  : "No audio output: " + audio.error();
			st.noticeUntilUs = nowUs() + kNoticeUs;
		}
		if (a == Action::Piano) {
			piano.setEnabled(!piano.enabled());
			st.notice = piano.enabled() ? (audio.enabled() ? "Piano on: pitch data is played as notes" : "Piano on, but the speakers are off")
			  : "Piano off";
			st.noticeUntilUs = nowUs() + kNoticeUs;
		}
	}
	endwin();
	return 0;
}
