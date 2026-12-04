// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#pragma once

// The pairing QR code, shown in the desktop's default image viewer for the phone app to scan.

#include <string>

namespace netmike {

class PairingQr {
  public:
	/// text: what the QR code holds (a pairing URI, see pairingUri()). caption: printed under it, for typing by hand
	/// if scanning fails (the formatted pairing code; the font has digits, capitals except I L O U, '-' and ' ').
	PairingQr(std::string text, std::string caption);
	/// Deletes the image file.
	~PairingQr();
	PairingQr(PairingQr const&) = delete;
	PairingQr& operator=(PairingQr const&) = delete;

	/// Writes the image (again, if it has gone) and opens it with xdg-open (macOS: open) without waiting.
	/// Returns a line for the log and the UI saying what happened. Never throws.
	std::string show();

  private:
	std::string m_text, m_caption;
	std::string m_path;  ///< Empty until written
};

}  // namespace netmike
