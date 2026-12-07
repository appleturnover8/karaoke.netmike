/* SPDX-License-Identifier: GPL-3.0-or-later */
/* SPDX-FileCopyrightText: 2026 appleturnover8 */
/* minimal_hub through the C API (capi/netmike.h): what a game in another language does, in C.
 *
 *   minimal_hub_c [performous|usdx|vocaluxe] [PEERS]
 *
 * Shows the pairing QR code, then the note each phone is singing, whenever one changes. PEERS: addresses of phones, as
 * for netmike_create(). Ctrl+C stops it. */
#ifndef _WIN32
#  define _POSIX_C_SOURCE 200809L
#endif

#include "netmike.h"

#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#  include <windows.h>
#else
#  include <time.h>
#endif

#define SLOTS 4

static volatile sig_atomic_t g_quit = 0;

static void onSignal(int signal) {
	(void)signal;
	g_quit = 1;
}

static void sleepMs(int ms) {
#ifdef _WIN32
	Sleep((DWORD)ms);
#else
	struct timespec t;
	t.tv_sec = ms / 1000;
	t.tv_nsec = (long)(ms % 1000) * 1000000L;
	nanosleep(&t, NULL);
#endif
}

/* Two characters per module, light ones painted, so that it is dark on light on any terminal */
static void printQr(netmike_hub* hub, char const* hubName) {
	static uint8_t modules[NETMIKE_QR_MAX];
	int const n = netmike_pairing_qr(hub, hubName, modules, (int32_t)sizeof modules);
	int const border = 4;
	for (int y = -border; n > 0 && y < n + border; ++y) {
		for (int x = -border; x < n + border; ++x) {
			int const dark = x >= 0 && y >= 0 && x < n && y < n && modules[y * n + x];
			fputs(dark ? "\033[40m  " : "\033[107m  ", stdout);
		}
		puts("\033[0m");
	}
}

/* "A4", "C#3", ...: the nearest note to freq (Hz) */
static void noteName(float freq, char* out, size_t size) {
	static char const* const names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
	int const midi = (int)lround(69.0 + 12.0 * log2(freq / 440.0));
	snprintf(out, size, "%s%d", names[midi % 12], midi / 12 - 1);
}

int main(int argc, char** argv) {
	if (netmike_api_version() != NETMIKE_API_VERSION) {
		fprintf(stderr, "libnetmike has API version %d, not %d\n", (int)netmike_api_version(), NETMIKE_API_VERSION);
		return 1;
	}
	int32_t analyzer = NETMIKE_ANALYZER_PERFORMOUS;
	if (argc > 1) {
		if (strcmp(argv[1], "usdx") == 0) analyzer = NETMIKE_ANALYZER_USDX;
		else if (strcmp(argv[1], "vocaluxe") == 0) analyzer = NETMIKE_ANALYZER_VOCALUXE;
		else if (strcmp(argv[1], "performous") != 0) {
			fprintf(stderr, "Usage: %s [performous|usdx|vocaluxe] [PEERS]\n", argv[0]);
			return 2;
		}
	}

	char text[1024];
	netmike_hub* hub = netmike_create(NULL, analyzer, SLOTS, 0, argc > 2 ? argv[2] : NULL, text, (int32_t)sizeof text);
	if (!hub) {
		fprintf(stderr, "Cannot start the hub: %s\n", text);
		return 1;
	}
	printQr(hub, "Minimal C hub");
	netmike_pairing_code(hub, text, (int32_t)sizeof text);
	printf("Pairing code: %s\n", text);
	fflush(stdout);

	signal(SIGINT, onSignal);
	char last[256] = "";
	while (!g_quit) {
		char line[256] = "";
		while (netmike_next_log(hub, text, (int32_t)sizeof text) > 0)
			if (!strstr(text, " stats: ")) printf("  log: %s\n", text);
		for (int32_t slot = 0; slot < SLOTS; ++slot) {
			netmike_slot info;
			netmike_pitch pitch;
			char note[16] = "-";
			netmike_slot_info(hub, slot, &info);
			/* Older than 250 ms: the phone has stopped sending, so silence */
			if (info.muted) strcpy(note, "muted");
			else if (netmike_latest_pitch(hub, slot, &pitch) && pitch.age_us < 250000) {
				if (pitch.freq > 0.0f) noteName(pitch.freq, note, sizeof note);
				else strcpy(note, "silent");
			}
			size_t const used = strlen(line);
			snprintf(line + used, sizeof line - used, "  [%d %.24s] %s", (int)slot + 1, info.name, note);
		}
		if (strcmp(line, last) != 0) puts(line);
		strcpy(last, line);
		fflush(stdout);
		sleepMs(50);
	}
	netmike_destroy(hub);
	return 0;
}
