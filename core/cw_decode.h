// SPDX-License-Identifier: GPL-3.0-or-later
//
// Addition 36: a CW decoder, from x6100_trx (libx6100 tools/x6100_trx.c, 2026-11-12):
// the audio down to about 8 kHz, a Goertzel tone detector on the CW pitch in 8 ms
// blocks, noise floor and peak followed, the key on above 60 % of the way between them
// and off below 40 %, a change taken after two blocks; the dit length follows the speed
// (5-50 WPM); a letter after 2 dits of silence, a word after 5.
//

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CW_DECODE_TEXT	256	/* characters kept; the oldest go first */

struct cw_decode {
	//
	// Input
	//
	uint32_t rate;		/* the audio rate */
	int decim;		/* samples summed for one at about 8 kHz */
	float block_rate;	/* rate / decim */
	int dec_n;
	float dec_acc;
	float blk[64];
	int nblk;

	//
	// Detector
	//
	float floor;		/* tone level: noise floor and peak, followed */
	float peak;
	float level;		/* the last block's tone level, 0..1 of the way floor..peak */
	bool key;		/* tone on (after the debounce) */
	int pend;		/* blocks the other state has lasted */
	int run;		/* blocks the present state has lasted */
	int settle;		/* blocks since the start, up to 40: the floor settles first */
	float dit_ms;		/* the dit length, followed */

	//
	// Output
	//
	char sym[8];		/* dits and dahs of the letter being received */
	int nsym;
	bool word_done;		/* the word space after the last letter is out */
	char text[CW_DECODE_TEXT + 1];
	int len;
	uint32_t count;		/* characters out, ever: a reader sees what is new */
};

//
// Use
//

void cw_decode_init(struct cw_decode *d, uint32_t rate);
void cw_decode_reset(struct cw_decode *d);	/* from the start, rate kept (the floor settles again) */
void cw_decode_feed(struct cw_decode *d, const float *pcm, size_t n, int pitch_hz);

//
// Results
//

int cw_decode_wpm(const struct cw_decode *d);			/* PARIS: 1200 / dit ms */
const char *cw_decode_text(const struct cw_decode *d);		/* the last CW_DECODE_TEXT characters */
void cw_decode_clear_text(struct cw_decode *d);
