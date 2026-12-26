// SPDX-License-Identifier: GPL-3.0-or-later
//
// FreeDV RADE receive and transmit (core addition 91, 2026-12-24; from wfba2, where it
// started). RADE is FreeDV's neural speech codec (rade_c, BSD-2): the receiver's SSB
// audio decoded to speech, played in place of the modem tones; the microphone encoded to
// modem audio sent in place of the mic while keyed. The call sign goes with each over as
// FreeDV's reliable text (freedv-backend, BSD-2): V2 streamed in the data symbols, V1 in
// the end-of-over frame. One RADE context (rade_c has one): receiving pauses while
// transmitting.
//
// Built with RADE when FDV_RADE is defined (tools/rade-build.sh makes the archives); else
// fdv_available() is false and the rest does nothing, so every target links.
//
// The host (wfba2, the Android app) gives what is its own through struct fdv_host and
// calls fdv_feed() each pass with the chosen receiver's audio; its audio layer calls
// fdv_audio_mix() from the playback callback and fdv_audio_capture() from the capture
// callback while fdv_host.audio_hooks(true) is in force.
//

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

//
// What the host provides
//

struct fdv_host {
	int (*ptt)(bool on, void *ud);			// key / unkey the rig; non-zero: refused
	bool (*ptt_state)(void *ud);			// the rig keyed now (as last commanded)
	void (*rx_mute)(int rx, bool on, void *ud);	// the receiver's own audio off while RADE runs
	void (*audio_hooks)(bool on, void *ud);		// fdv_audio_mix / fdv_audio_capture in or out
	void (*log)(const char *msg, void *ud);		// a line for the log, or NULL
	void *ud;
};

struct fdv_status {
	bool running;
	int rx;				// 0 MAIN, 1 SUB
	bool v2;			// RADE V2, else V1
	bool sync;			// the modem in sync: speech is decoded
	float snr_db;			// SNR in 3 kHz while in sync
	float foff_hz;			// frequency offset while in sync
	int mistune;			// V2: -1 tune lower, +1 tune higher, 0 within range
	// The search (2026-12-25), once a second:
	bool audio;			// audio of the receiver reaches the modem
	float level_db;			// its level, dB under full scale (RMS)
	int match;			// V2 without sync: the detector, % of what sync takes (noise 35-60); -1 V1, not known
	uint32_t eoo;			// ends of over seen
	uint32_t frames;		// 10 ms speech frames decoded
	char callsign[16];		// the last call sign decoded, "" none yet
	uint32_t calls;			// call signs decoded
	bool tx_armed;			// TX RADE on: the host's PTT sends RADE
	bool tx;			// transmitting RADE now (until the end of over is out)
	char note_tx[64];		// why RADE transmit does not run, or ""
	char note[64];			// why it does not run, or ""
};

//
// Set-up
//

void fdv_init(const struct fdv_host *host);	// before anything else; the struct is copied
bool fdv_available(void);			// built with RADE
void fdv_shutdown(void);			// at exit

//
// Receive
//

int fdv_start(int rx, bool v2);			// RADE V1 / V2 on MAIN (0) or SUB (1)
void fdv_stop(void);
// Each pass: the chosen receiver's audio (mono, +-1.0) at its rate, and its AF 0-255 with
// 0 for muted (the speech follows it as the receiver's audio would)
void fdv_feed(const float *rx, size_t n, uint32_t rate, int af);
void fdv_get(struct fdv_status *out);

//
// Transmit
//

void fdv_set_callsign(const char *call);	// MY CALL: upper case, printable, no spaces
const char *fdv_callsign(void);
void fdv_tx_arm(bool on);			// TX RADE
bool fdv_tx_armed(void);
int fdv_tx_key(bool on);			// on: keys through fdv_host.ptt; off: end of over, then unkey

// How long the rig buffers the TX audio, ms (profile.tx_latency; 2026-12-26): PTT stays on that
// much longer, else the end of over is cut off on the air. At each connect
void fdv_set_tx_latency(int ms);

// The rig's mode for RADE (2026-12-25): true and a short warning in out when it is wrong.
// FreeDV has standardized on USB for RADE: V2 off USB (USB-D) is warned of; V1 on LSB is
// not (older V1 stations used LSB on 40, 80 and 160 m); anything but USB / LSB is. An
// unknown mode (NULL, ""): no warning
bool fdv_mode_warning(bool v2, const char *mode, char *out, size_t n);

// While not in sync (2026-12-25): what the receiver does
enum fdv_search {
	FDV_SEARCHING,
	FDV_TUNE_HIGHER,	// a V2 signal, more than 31 Hz off
	FDV_TUNE_LOWER,
	FDV_NO_AUDIO,		// nothing comes from the rig
	FDV_SILENCE,		// squelch, mute
};

enum fdv_search fdv_search_state(const struct fdv_status *st);
// The same as text, always 18 characters wide: "search  45% -32 dB", "TUNE HIGHER -32 dB",
// "no audio", "silence (squelch?)"; true for all but searching (needs attention)
bool fdv_search_text(const struct fdv_status *st, char *out, size_t n);

//
// From the host's audio callbacks (any thread), while the hooks are in
//

void fdv_audio_mix(float *stereo, size_t frames, uint32_t rate);	// the speech added
void fdv_audio_capture(float *mono, size_t n, uint32_t rate);		// the mic replaced while keyed
