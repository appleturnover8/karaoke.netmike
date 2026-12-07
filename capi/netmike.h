/* SPDX-License-Identifier: GPL-3.0-or-later */
/* SPDX-FileCopyrightText: 2026 appleturnover8 */
#ifndef NETMIKE_H
#define NETMIKE_H

/*
 * The Net Mike hub (hub/hub.hh) as a plain C library, for karaoke games that are not written in C++: anything that can
 * call a C function can use it (Pascal, C#, Rust, Python, ...). See docs/API.md, section 14.
 *
 * Conventions, the same for every function:
 *  - Every integer has a fixed size, and "booleans" are int32_t 0 or 1. The calling convention is C's (cdecl).
 *  - Strings are UTF-8 and end with a NUL. The caller owns every buffer; nothing returned ever has to be freed, except
 *    the hub itself (netmike_destroy).
 *  - A function that fills a string buffer returns the length of the whole string in bytes, without the NUL, or -1 on
 *    failure. If that is not less than size, the string was cut to fit (never inside a character). The buffer always
 *    ends with a NUL if size > 0. buffer may be NULL if size is 0, to ask for the length.
 *  - Nothing throws and nothing calls back: the game polls. A NULL hub or a slot out of range is not an error, but
 *    "nothing there".
 *  - Every function may be called from any thread, except that nothing may use a hub during or after its
 *    netmike_destroy().
 *  - Slots are 0-based here; show them 1-based.
 */

#include <stdint.h>

#if defined(_WIN32)
#  if defined(NETMIKE_C_BUILDING)
#    define NETMIKE_API __declspec(dllexport)
#  else
#    define NETMIKE_API __declspec(dllimport)
#  endif
#  define NETMIKE_CALL __cdecl
#elif defined(__GNUC__)
#  define NETMIKE_API __attribute__((visibility("default")))
#  define NETMIKE_CALL
#else
#  define NETMIKE_API
#  define NETMIKE_CALL
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Changes whenever existing callers would break: a changed function, struct or constant. New functions do not change
 * it. It is also the number in the library's file name on Linux (libnetmike.so.1). */
#define NETMIKE_API_VERSION 1

/* The most phones a hub accepts */
#define NETMIKE_MAX_SLOTS 11

/* The pitch analysis the phones run: the game's own, so that phones score as its wired microphones do */
#define NETMIKE_ANALYZER_UNKNOWN (-1) /* Only in netmike_slot: the phone has not said yet */
#define NETMIKE_ANALYZER_PERFORMOUS 0
#define NETMIKE_ANALYZER_USDX 1 /* UltraStar Deluxe */
#define NETMIKE_ANALYZER_VOCALUXE 2

/* Flags for netmike_create() */
#define NETMIKE_NO_MDNS 1u /* Do not look for phones with mDNS */
#define NETMIKE_NO_SCAN 2u /* Never scan the local network for phones when mDNS finds none */

/* State of a slot */
#define NETMIKE_WAITING 0        /* Free: no phone */
#define NETMIKE_CONNECTING 1
#define NETMIKE_AUTHENTICATING 2
#define NETMIKE_NEGOTIATING 3
#define NETMIKE_CONNECTED 4

typedef struct netmike_hub netmike_hub;

/* 16 bytes, no padding */
typedef struct netmike_pitch {
	int64_t age_us; /* How long ago this was sung, in microseconds. Older than about 250000: the phone has stopped
	                 * sending (out of range, or its app went to the background), so treat it as silence. */
	float freq;     /* Hz; 0 = no tone */
	float level_db; /* dB, 0 = full scale, -200 = nothing. With NETMIKE_ANALYZER_USDX and _VOCALUXE, the loudest sample
	                 * of the analysed window: 20 * log10(MaxVolume). */
} netmike_pitch;

/* 408 bytes, no padding */
typedef struct netmike_slot {
	int32_t state;    /* NETMIKE_WAITING to NETMIKE_CONNECTED */
	int32_t analyzer; /* NETMIKE_ANALYZER_...: what the phone really runs. An older app may not have the one asked for,
	                   * and goes on with Performous'. */
	int32_t muted;    /* 1: the player has muted the phone, so it sends nothing */
	int32_t colour;   /* The player's colour, 0xRRGGBB; -1 until the phone has said */
	float rtt_ms;     /* Network round trip; -1 = not known */
	float age_ms;     /* Average age of pitch on arrival, from singing to receipt; -1 = not known */
	char name[128];   /* The player's name; "" until the phone has said */
	char status[256]; /* One line for people, in English */
} netmike_slot;

/* NETMIKE_API_VERSION of the library itself. Check that it is the one the game was written for. */
NETMIKE_API int32_t NETMIKE_CALL netmike_api_version(void);

/* Starts a hub, which looks for phones at once if slots > 0. Returns NULL on failure, with the reason in error.
 *   pairing_code  as netmike_pairing_code() gives it, in any grouping or case. NULL or "": a new random one, which is
 *                 what a game should normally use each time it starts.
 *   analyzer      NETMIKE_ANALYZER_PERFORMOUS, _USDX or _VOCALUXE
 *   slots         how many phones to accept: 0 to NETMIKE_MAX_SLOTS
 *   flags         0, or NETMIKE_NO_MDNS and NETMIKE_NO_SCAN added together
 *   peers         addresses of phones to connect to besides the ones found: numeric, local, separated by commas, with
 *                 an optional port ("192.168.1.20, 192.168.1.21:47300, [fe80::1]:47300"). NULL or "": none.
 *   error         a buffer for the reason, or NULL */
NETMIKE_API netmike_hub* NETMIKE_CALL netmike_create(char const* pairing_code, int32_t analyzer, int32_t slots,
	uint32_t flags, char const* peers, char* error, int32_t error_size);

/* Disconnects every phone and stops the hub. Takes a moment, so not for every frame. NULL is ignored. Call it before
 * the program ends or unloads the library. A new hub may be created afterwards. */
NETMIKE_API void NETMIKE_CALL netmike_destroy(netmike_hub* hub);

/* How many phones to accept, 0 to NETMIKE_MAX_SLOTS (others are cut to that). Lowering it disconnects the phones in the
 * highest slots. Takes effect within a moment. */
NETMIKE_API void NETMIKE_CALL netmike_set_slots(netmike_hub* hub, int32_t slots);

/* The newest pitch of the phone in slot. Returns 1 and fills *pitch; or returns 0, with *pitch set to silence, while
 * there is no phone, or it is muted or has not sent any yet. Cheap: for the scoring loop. Check age_us. */
NETMIKE_API int32_t NETMIKE_CALL netmike_latest_pitch(netmike_hub* hub, int32_t slot, netmike_pitch* pitch);

/* What to show about slot, up to about 0.1 s old. Returns 1 and fills *info; or returns 0, with *info set to an empty
 * waiting slot, if the hub has no such slot. Can be called every frame. A player has joined when name becomes other
 * than "", and has left when it becomes "" again. */
NETMIKE_API int32_t NETMIKE_CALL netmike_slot_info(netmike_hub* hub, int32_t slot, netmike_slot* info);

/* The pairing code, grouped for reading and typing: XXXX-XXXX-... */
NETMIKE_API int32_t NETMIKE_CALL netmike_pairing_code(netmike_hub* hub, char* buffer, int32_t size);

/* What the phone app scans, to show as a QR code: netmike://pair?... hub_name: the game's name, for the phone to show;
 * may be NULL. */
NETMIKE_API int32_t NETMIKE_CALL netmike_pairing_uri(netmike_hub* hub, char const* hub_name, char* buffer, int32_t size);

/* The QR code of netmike_pairing_uri(), for a game without a QR code library. Returns its width (and height) n in
 * modules, the squares it is made of, or -1 on failure. If size is at least n * n, fills modules with them, one byte
 * each, row by row from the top left: 1 = dark, 0 = light. Otherwise modules is not touched, and may be NULL.
 * NETMIKE_QR_MAX bytes are always enough. Draw it dark on light with a light border 4 modules wide, or phones may not
 * be able to read it. */
#define NETMIKE_QR_MAX 31329 /* 177 * 177: the largest QR code there is */
NETMIKE_API int32_t NETMIKE_CALL netmike_pairing_qr(netmike_hub* hub, char const* hub_name, uint8_t* modules, int32_t size);

/* Takes the oldest line of the hub's log that has not been read yet. Returns its length, or 0 if there is none. Call it
 * until it returns 0, about once a second; 1024 bytes are plenty. The line is gone even if it was cut. The hub keeps
 * the newest 1000 lines. Lines containing " stats: " come every 5 seconds per phone, and are for debugging. */
NETMIKE_API int32_t NETMIKE_CALL netmike_next_log(netmike_hub* hub, char* buffer, int32_t size);

#ifdef __cplusplus
}
#endif

#endif
