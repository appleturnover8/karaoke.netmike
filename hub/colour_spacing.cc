// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
#include "colour_spacing.hh"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace netmike {

namespace {
	using Lab = std::array<double, 3>;

	double linear(std::uint32_t channel) {
		double const c = channel / 255.0;
		return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
	}

	/// sRGB 0xRRGGBB -> OKLab, with Ottosson's matrices
	Lab oklab(std::uint32_t rgb) {
		double const r = linear(rgb >> 16 & 0xFF), g = linear(rgb >> 8 & 0xFF), b = linear(rgb & 0xFF);
		double const l = std::cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
		double const m = std::cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
		double const s = std::cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
		return {0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s,
		  1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
		  0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s};
	}

	double distance(Lab const& a, Lab const& b) {
		return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
	}

	/// How far a candidate strays from the wanted colour, counting a change of hue kHueWeight times as much as the same
	/// change of lightness or saturation (chroma), so that the colour keeps its hue where it can
	constexpr double kHueWeight = 3.0;
	double stray(Lab const& from, Lab const& to) {
		double const dL = to[0] - from[0];
		double const dC = std::hypot(to[1], to[2]) - std::hypot(from[1], from[2]);
		double const da = to[1] - from[1], db = to[2] - from[2];
		double const dH2 = std::max(0.0, da * da + db * db - dC * dC);  // The rest of the a,b difference is hue
		return std::sqrt(dL * dL + dC * dC + kHueWeight * kHueWeight * dH2);
	}
}

double colourDistance(std::uint32_t a, std::uint32_t b) {
	return distance(oklab(a), oklab(b));
}

std::uint32_t distinctColour(std::uint32_t wanted, std::vector<std::uint32_t> const& taken, double minDistance) {
	wanted &= 0xFFFFFF;
	std::vector<Lab> others;
	for (std::uint32_t rgb: taken) others.push_back(oklab(rgb));
	auto nearestOther = [&](Lab const& lab) {
		double nearest = std::numeric_limits<double>::infinity();
		for (Lab const& other: others) nearest = std::min(nearest, distance(lab, other));
		return nearest;
	};
	Lab const target = oklab(wanted);
	if (nearestOther(target) >= minDistance) return wanted;
	// Every sRGB colour on a grid of 52 steps per channel (0, 5, ..., 255): about 140,000 to try
	constexpr std::uint32_t step = 5;
	std::uint32_t best = wanted, farthest = wanted;
	double bestDistance = std::numeric_limits<double>::infinity(), farthestNearest = nearestOther(target);
	for (std::uint32_t r = 0; r <= 255; r += step) {
		for (std::uint32_t g = 0; g <= 255; g += step) {
			for (std::uint32_t b = 0; b <= 255; b += step) {
				std::uint32_t const rgb = r << 16 | g << 8 | b;
				Lab const lab = oklab(rgb);
				double const nearest = nearestOther(lab);
				if (nearest >= minDistance) {
					double const d = stray(target, lab);
					if (d < bestDistance) { bestDistance = d; best = rgb; }
				} else if (nearest > farthestNearest) {
					farthestNearest = nearest;
					farthest = rgb;
				}
			}
		}
	}
	return bestDistance < std::numeric_limits<double>::infinity() ? best : farthest;
}

}  // namespace netmike
