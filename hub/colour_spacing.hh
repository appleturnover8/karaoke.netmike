// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#pragma once

// Keeping the players' colours apart: how different two colours look, and the colour nearest to the one a player
// asked for that looks different enough from all the others.
//
// Differences are measured in OKLab (Björn Ottosson, 2020), a perceptual colour space: the straight-line distance
// between two colours there follows how different they look, from about 0.02 (just noticeable) to 1.0 (black to
// white). Summing the differences of the RGB channels does not: #ffff00 and #ffff64 differ by 100 and look nearly
// alike, #000080 and #0000d0 differ by 80 and are plainly different.

#include <cstdint>
#include <vector>

namespace netmike {

/// How far apart two players' colours must be, in OKLab. Red and crimson (0.077) are too close; dodger blue and
/// deep sky blue (0.127) are far enough.
constexpr double kMinColourDistance = 0.1;

/// The OKLab distance between two sRGB colours (0xRRGGBB): 0 for the same, 1 for black and white.
double colourDistance(std::uint32_t a, std::uint32_t b);

/// wanted itself if it is at least minDistance from every colour in taken; else the colour nearest to it that is,
/// from a grid of every fifth sRGB level. "Nearest" counts a change of hue three times as much as a change of
/// lightness or saturation, so ivory beside white becomes a stronger yellow (#f5f5af) and red beside red a darker red
/// (#cd140a). If no colour is far enough from all of them, the one farthest from its nearest. Takes about 25 ms.
std::uint32_t distinctColour(std::uint32_t wanted, std::vector<std::uint32_t> const& taken,
  double minDistance = kMinColourDistance);

}  // namespace netmike
