// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
// Tests PhoneSession::setMinLevel(): the phone's own singer counts, someone quieter nearby does not. Synthesised voices go
// straight into a PhoneSession, faster than real time; nothing connects to it.

#include "phone_session.hh"
#include "protocol.hh"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

using namespace netmike;

namespace {
	int g_failures = 0;

	void check(bool ok, std::string const& what) {
		std::cout << (ok ? "  ok    " : "  FAIL  ") << what << std::endl;
		if (!ok) ++g_failures;
	}

	PhoneOptions options() {
		PhoneOptions o;
		o.code = generatePairingCode();
		o.port = 0;
		o.advertise = false;
		return o;
	}

	class Room {
	  public:
		/// How many of the 10 ms frames had a tone near freq, and how many were too quiet
		struct Heard { int frames = 0, own = 0, neighbour = 0, tooQuiet = 0; };

		explicit Room(float minDb): m_session(options()) { m_session.setMinLevel(minDb); }
		PhoneSession& session() { return m_session; }

		/// Sings for a time: each voice's level goes evenly from one to the other (peak, dBFS; -200: not singing)
		Heard sing(double seconds, double ownFrom, double ownTo, double neighbourDb) {
			Heard h;
			std::vector<float> chunk(480);
			int const chunks = static_cast<int>(seconds * 100.0);
			for (int c = 0; c < chunks; ++c) {
				double const ownDb = ownFrom + (ownTo - ownFrom) * c / chunks;
				for (float& v: chunk) v = voice(m_ownPhase, kOwn, ownDb) + voice(m_neighbourPhase, kNeighbour, neighbourDb);
				m_session.feed(chunk.data(), chunk.size(), nowUs());
				PhoneStatus const s = m_session.status();
				++h.frames;
				h.own += near(s.freq, kOwn);
				h.neighbour += near(s.freq, kNeighbour);
				h.tooQuiet += s.tooQuiet;
				level = s.peakDb;
			}
			return h;
		}
		static constexpr double kOwn = 220.0, kNeighbour = 330.0;
		float level = -200.0f;  ///< The newest, as the app's meter shows it
	  private:
		static bool near(float freq, double wanted) { return std::abs(freq - wanted) < 5.0; }
		/// A tone with overtones, as a voice has; its peak is at most db
		static float voice(double& phase, double freq, double db) {
			phase += 2.0 * 3.14159265358979 * freq / 48000.0;
			double const v = 0.57 * std::sin(phase) + 0.29 * std::sin(2.0 * phase) + 0.14 * std::sin(3.0 * phase);
			return static_cast<float>(std::pow(10.0, db / 20.0) * v);
		}
		PhoneSession m_session;
		double m_ownPhase = 0.0, m_neighbourPhase = 0.0;
	};

	constexpr double kNone = -200.0;
	/// All but the moment the analysis needs to start
	bool most(int n, Room::Heard const& h) { return n > h.frames * 9 / 10; }
	bool mostOwn(Room::Heard const& h) { return most(h.own, h); }
}

int main() {
	std::cout << "Off: the neighbour is taken for the singer" << std::endl;
	{
		Room room(-200.0f);
		check(mostOwn(room.sing(1.0, -10, -10, -27)), "the singer is heard");
		auto const h = room.sing(1.0, kNone, kNone, -27);
		check(h.neighbour > 80, "so is the neighbour, once the singer stops");
		check(h.tooQuiet == 0, "nothing is too quiet");
	}
	std::cout << "On, between the two" << std::endl;
	{
		Room room(-21.0f);
		check(mostOwn(room.sing(1.0, -10, -10, kNone)), "the singer is heard alone");
		check(mostOwn(room.sing(1.0, -10, -10, -27)), "the singer is heard over the neighbour");
		auto const h = room.sing(1.0, kNone, kNone, -27);
		check(h.neighbour == 0, "the neighbour is not, once the singer stops");
		check(h.tooQuiet > 80, "and is shown as too quiet");
		check(std::abs(room.level + 29.0f) < 4.0f, "the meter still shows the neighbour's level: " + std::to_string(room.level));
		check(mostOwn(room.sing(1.0, -10, -10, -27)), "the singer is heard again");
		room.sing(0.5, kNone, kNone, kNone);
		check(room.sing(0.5, kNone, kNone, kNone).tooQuiet == 0, "silence is not too quiet");
	}
	std::cout << "A note that fades" << std::endl;
	{
		Room room(-25.0f);
		room.sing(0.5, -18, -18, kNone);
		auto const faded = room.sing(1.0, -18, -28, kNone);
		check(faded.tooQuiet == 0 && mostOwn(faded), "goes on a little below the level");
		check(room.sing(1.0, -40, -40, kNone).own < 20, "but not far below it");
		check(room.sing(1.0, -29, -29, kNone).own == 0, "and does not begin below it");
	}
	std::cout << "A neighbour just below the level, right after the singer" << std::endl;
	{
		Room room(-25.0f);
		room.sing(0.5, -5, -5, -28);
		check(room.sing(1.0, kNone, kNone, -28).neighbour == 0, "does not take over the note");
	}
	std::cout << "Changed while singing" << std::endl;
	{
		Room room(-10.0f);
		check(room.sing(0.5, -20, -20, kNone).own == 0, "too high a level ignores the singer");
		room.session().setMinLevel(-200.0f);
		check(room.sing(0.5, -20, -20, kNone).own > 40, "off again, the singer is heard");
	}
	std::cout << (g_failures ? std::to_string(g_failures) + " failed" : "All passed") << std::endl;
	return g_failures ? 1 : 0;
}
