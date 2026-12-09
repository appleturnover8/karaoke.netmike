// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Performous developers (RingBuffer, through Vocaluxe's copy of Performous' pitch.hh)
// SPDX-FileCopyrightText: 2026 appleturnover8 (this reduction)
#pragma once

// Stands in for Vocaluxe's PitchTracker/performous/pitch.hh, which ptAKF.h includes. Of that file ptAKF uses only
// RingBuffer, so this has only RingBuffer, copied unchanged from it (Vocaluxe commit eeb19bf7). The rest of the
// original is Vocaluxe's copy of Performous' analyser, a separate pitch detection that Net Mike has in its own,
// newer copy (analyzer/performous/ in Net Mike); with both, a phone would hold two different classes Analyzer and Tone.
//
// Two differences from the original, neither of which changes what ptAKF computes:
//
// - RingBuffer is in a namespace (and brought into the global one for ptAKF.h): Net Mike's analyzer/performous/ has a different
//   class template RingBuffer in the global namespace, and one program may not hold two.
// - std::abs is brought into the global namespace. ptAKF.cpp measures the volume with an unqualified abs(float).
//   Visual C++ (Vocaluxe's Windows build) declares abs(float) globally in <cmath>, and so does LLVM's libc++
//   (Android); GCC's libstdc++ declares there only C's abs(int), which would turn every sample of [-1, 1] into 0,
//   so that nothing is ever loud enough to analyse.
//
// Vocaluxe's original also includes ../compatibility.h, which only helps Visual C++ 2012 and older: not needed.

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdlib>
#include <list>
#include <vector>

using std::abs;

namespace vocaluxe_performous {

/// Lock-free ring buffer. Discards oldest data on overflow (not strictly thread-safe).
template <size_t SIZE> class RingBuffer {
public:
	constexpr static size_t capacity = SIZE;
	RingBuffer(): m_read(), m_write() {}  ///< Initialize empty buffer
	template <typename InIt> void insert(InIt begin, InIt end) {
		size_t r = m_read;  // The read position
		size_t w = m_write;  // The write position
		bool overflow = (static_cast<size_t>(end - begin) >= SIZE - size());
		while (begin != end) {
			m_buf[w] = *begin++;  // Copy sample
			w = modulo(w + 1);  // Update cursor
		}
		m_write = w;
		if (overflow) m_read = modulo(w + 1);  // Reset read pointer on overflow
	}
	/// Read data from current position if there is enough data to fill the range (otherwise return false). Does not move read pointer.
	template <typename OutIt> bool read(OutIt begin, OutIt end) {
		size_t r = m_read;
		if (size() < static_cast<size_t>(end - begin)) return false;  // Not enough audio available
		while (begin != end) *begin++ = m_buf[r++ % SIZE];  // Copy audio to output iterator
		return true;
	}
	void pop(size_t n) { m_read = modulo(m_read + n); } ///< Move reading pointer forward.
	size_t size() const { return modulo(m_write - m_read); }
private:
	static size_t modulo(size_t idx) { return idx % SIZE; }  ///< Modulo operation with proper rounding (handles slightly "negative" idx as well)
	float m_buf[SIZE];
	volatile size_t m_read, m_write;  ///< The indices of the next read/write operations. read == write implies that buffer is empty.
};

}  // namespace vocaluxe_performous

using vocaluxe_performous::RingBuffer;
