// SPDX-License-Identifier: GPL-3.0-only
//
// Yaesu System Fusion, C4FM, the other way (core addition 97, 2027-01-02): frames made from
// call signs and voice bits, the inverse of ysf_frame.h (same sources, hence this file's
// licence), and a test signal as audio for a rig's FM modulator: 4800 symbols/s, four
// levels, root raised cosine 0.2. The voice comes from the caller (addition 98); without it
// the frames are AMBE+2's silence.
//

#pragma once

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/ysf_frame.h"

//
// Frames: symbols as levels, +-1 and +-3
//

void ysf_tx_fich(int8_t sym[YSF_FRAME_SYMS], const struct ysf_fich *f);		/* the sync and the FICH */
// Header and terminator: dst, src, down, up, ten characters each, filled up with spaces
void ysf_tx_header(int8_t sym[YSF_FRAME_SYMS], const char *dst, const char *src, const char *down, const char *up);
// V/D mode 2 (DN): the data channel's ten characters and five voice frames of 49 bits
void ysf_tx_vd2(int8_t sym[YSF_FRAME_SYMS], const char *text, const uint8_t voice[YSF_VOICE_MAX][49]);

//
// An over as audio, the test signal or speech: a run-in, a header, DN frames from call to all,
// a terminator
//

#define YSF_TX_LEVEL_MAX	(-6)		/* dB: the highest without clipping (the peaks are 5 dB over the outer symbols) */
#define YSF_TX_RUN_IN		960		/* symbols, 200 ms: the rig's transmitter settles */
#define YSF_TX_SPAN		8		/* the filter reaches this many symbols to each side */
#define YSF_TX_STEPS		64		/* its table, steps a symbol */

struct ysf_tx_opt {
	char call[YSF_CALL_MAX];
	int level_db;		/* the outer symbols (+-3), dB under full scale */
	bool invert;		/* upside down */
	bool deemph;		/* the highs taken down 6 dB an octave above 300 Hz, for a rig that raises them: needs more level */
	int frames;		/* without voice: of 100 ms between header and terminator */
	// The voice of the next DN frame, five frames of 20 ms; false: the over ends. Called from
	// ysf_tx_fill, once in 100 ms. NULL: frames of silence
	bool (*voice)(void *ud, uint8_t voice[YSF_VOICE_MAX][49]);
	void *ud;
};

struct ysf_tx {
	struct ysf_tx_opt opt;
	float gain;
	float taps[2 * YSF_TX_SPAN * YSF_TX_STEPS + 2];

	//
	// Where it is
	//
	int8_t sym[YSF_FRAME_SYMS];	/* the frame being sent */
	int frame;			/* its number: 0 the header */
	bool last;			/* it is the terminator */
	bool over;			/* that is out */
	int at;				/* the next symbol in it */
	int run_in;			/* symbols of the run-in to go */
	int tail;			/* symbols of nothing after it, for the filter */
	float past[2 * YSF_TX_SPAN + 1];	/* the symbols the filter sees */
	double phase;			/* within a symbol, 0-1 */
	float de;			/* the de-emphasis */
	atomic_bool done;
};

void ysf_tx_start(struct ysf_tx *t, const struct ysf_tx_opt *opt);	/* not while it is being filled from */
void ysf_tx_fill(struct ysf_tx *t, float *out, size_t n, uint32_t rate);	/* one thread; zeros after the end */
bool ysf_tx_done(const struct ysf_tx *t);	/* any thread: all of it is out */
