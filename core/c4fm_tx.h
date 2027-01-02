// SPDX-License-Identifier: GPL-3.0-or-later
//
// C4FM transmit (core addition 98, 2027-01-02): the microphone as Yaesu System Fusion, DN
// (V/D mode 2), direct and to all, through the rig's FM modulator: speech from the vocoder
// (c4fm_voc.h), frames and modulation from ysf_tx.h, sent in place of the microphone
// (tx_set_source). And the transmit test of addition 97: 10 s of the same signal without speech.
//
// - MAIN is set to FM-D (or FM), FIL1, before the first over, as the deviation follows the
//   filter on some rigs. Its mode comes back after a test, and for speech when it is disarmed
//   or the rig disconnected, unless another was chosen by hand meanwhile.
// - Not from DV: leaving it leaves the repeater (DR) too, which could not be put back.
// - The speech is brought to about the level of other stations, whatever the microphone gives.
// - PTT off: the speech still inside goes out, then the end of the over, then the rig is
//   unkeyed, once its audio buffer has played.
// - The rig's level of the LAN audio (LAN MOD Level) and level_db set the deviation: 2.7 kHz
//   for the outer symbols is right.
//
// The host's main thread only. The rig's guards (the PTT time-out, SWR, where TX is not
// allowed) stay as they are, in the session.
//

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/rigfile.h"
#include "core/tx_audio.h"
#include "core/ysf_tx.h"
#include "model/radio_state.h"

#define C4FM_TX_LEVEL_DEFAULT	(-31)		/* with the LAN MOD Level at 50 %: errors from -27 up (IC-9700 to IC-705) */
#define C4FM_TX_LEVEL_MIN	(-50)
#define C4FM_TX_LEVEL_MAX	YSF_TX_LEVEL_MAX

//
// What the host provides: slot is the receiver as radio_state.rx[] has it; at_end: a
// disconnect follows (session_at_end_mode)
//

struct c4fm_tx_host {
	int (*ptt)(bool on);			// key / unkey the rig; non-zero: refused
	int (*source)(const struct tx_audio_source *src);	// tx_set_source; NULL: the mic
	int (*set_mode)(int slot, int mode_num, int data, int filter, bool at_end);
	void (*log)(const char *msg);		// or NULL
};

//
// One pass: the rig as it is
//

struct c4fm_tx_in {
	bool up;				// connected
	bool audio;				// TX audio runs (microphone, TX codec)
	bool ptt;				// keyed, as last commanded
	const struct radio_state *st;
	const struct rig_def *def;		// NULL: not known yet
	int slot;				// MAIN: its index in st->rx[], or -1
	const char *notice;			// the core's last one on PTT, or ""
	int latency_ms;				// the rig's TX audio buffer (profile.tx_latency)
	int64_t now_ms;
};

//
// The settings
//

struct c4fm_tx_set {
	int level_db;				// the outer symbols, dB under full scale
	bool fm;				// plain FM in place of FM-D (some rigs want it for 9600 bps)
	bool invert;				// upside down
	bool deemph;				// for a rig that raises the highs: needs more level
};

struct c4fm_tx_status {
	bool armed;				// the host's PTT sends C4FM
	bool keyed;				// PTT of the host is on (the over before may still go out)
	bool busy;				// an over or a test, until unkeyed
	bool test;				// it is the test
	bool on_air;				// keyed
	float mic_db;				// the microphone's speech, dB under full scale (RMS), while on air
};

void c4fm_tx_init(const struct c4fm_tx_host *host);	// the struct is copied
void c4fm_tx_get_settings(struct c4fm_tx_set *out);
void c4fm_tx_settings(const struct c4fm_tx_set *s);	// from the next over on
bool c4fm_tx_available(void);				// built with the encoder
void c4fm_tx_arm(bool on);
bool c4fm_tx_armed(void);
int c4fm_tx_key(bool on);				// the host's PTT while armed; non-zero: why is in the text
void c4fm_tx_test(void);				// begin it, or end it early
void c4fm_tx_pass(const struct c4fm_tx_in *in);
void c4fm_tx_end(void);					// before a disconnect: unkeyed, the mode back with it
void c4fm_tx_get(struct c4fm_tx_status *out);

// "TEST TX: ..." or "TX C4FM: ...", while it runs and a while after, "" else; true for a
// warning
bool c4fm_tx_text(char *out, size_t n);
