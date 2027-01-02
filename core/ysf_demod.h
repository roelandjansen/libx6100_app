// SPDX-License-Identifier: GPL-3.0-or-later
//
// C4FM symbols out of a receiver's audio (core addition 96, 2027-01-02): 4800 symbols/s of four
// levels, in frames of 480 that start with a known sync. In: audio at 48 kHz, one of
// - the FM audio as the rig sends it: filtered for speech (de-emphasis, the lowest tones
//   cut), which an equalizer undoes frame by frame
// - the 12 kHz IF (LAN AF/IF Output: IF): demodulated here
// told apart by where the signal is. Out: each frame's symbols, soft, nominal +-1 and +-3.
//
// Finding the sync by correlation and following it from frame to frame is how G4KLX's MMDVM
// does it (YSFRX.cpp, GPL version 2 or later); written anew for floating point, with the
// equalizer.
//

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/ysf_frame.h"

#define YSF_RATE	48000
#define YSF_SPS		10			/* samples a symbol */

struct ysf_demod_frame {
	float sym[YSF_FRAME_SYMS];
	float err;		/* RMS distance from the nearest level, of 1 (half the spacing); noise 0.58 */
	bool first;		/* the first since the sync was found: a new signal */
	bool sure;		/* its own sync was there */

	//
	// How it came in, without the equalizer (addition 97): what a radio without one makes of
	// it. Of use from the IF; the FM audio has the rig's speech filter in it
	//
	float raw_err;		/* RMS distance of the symbols from their levels, of 1: see err */
	float dev_hz;		/* from the IF: the outer symbols' deviation, nominal 2700; else 0 */
	bool inverted;		/* upside down */
};

struct ysf_demod;

struct ysf_demod *ysf_demod_new(void);
void ysf_demod_free(struct ysf_demod *d);
void ysf_demod_reset(struct ysf_demod *d);

// Samples in, +-1.0 at 48 kHz; frame is called for each one complete. What frame returns:
// false ends following this signal (the last frame of an over, or no frame at all)
typedef bool (*ysf_demod_cb)(const struct ysf_demod_frame *f, void *ud);
void ysf_demod_push(struct ysf_demod *d, const float *in, size_t n, ysf_demod_cb frame, void *ud);

bool ysf_demod_locked(const struct ysf_demod *d);	/* following a signal */
bool ysf_demod_is_if(const struct ysf_demod *d);	/* the input is the 12 kHz IF */
