// SPDX-License-Identifier: GPL-3.0-or-later
//
// Scope in CENTER mode: the spectrum follows the VFO at once (2026-12-19).
//
// A tap on a signal set the frequency at once, but the rows of the old centre kept
// coming for a moment: the VFO line went to the signal and back to the middle when
// the rig's rows of the new centre arrived. On the rig the line stays in the middle
// and the spectrum moves. Here the frequency change shifts the rows drawn by as much,
// until rows of the new centre come (their centre moved by the shift) or for
// C_SCOPE_FOLLOW_MS at most. A centre change the rig's rows showed just before the
// frequency (the rig's knob: rows and frequency in either order) is not shifted again.
// A change wider than the view (another band, MAIN / SUB) is not shifted either.
//

#pragma once

#include <stdbool.h>
#include <stdint.h>

struct scope_follow {

	//
	// The shift: drawn centre = the rows' centre + shift_hz
	//
	int64_t shift_hz;
	uint32_t shift_ms;	// set at

	//
	// What was seen last
	//
	bool have_mid;
	uint64_t mid_hz;	// the rows' centre
	uint64_t span_hz;	// and width
	bool have_vfo;
	uint64_t vfo_hz;
	uint32_t moved_ms;	// the rows' centre moved at
	int64_t moved_hz;	// by
};

//
// Feeding it; centre: the scope is in CENTER mode (anything else: no shift)
//

void scope_follow_reset(struct scope_follow *f);
void scope_follow_vfo(struct scope_follow *f, bool centre, uint64_t hz, uint32_t now_ms);
void scope_follow_row(struct scope_follow *f, bool centre, uint64_t low_hz, uint64_t high_hz, uint32_t now_ms);

//
// The shift to draw with now, 0 once it timed out
//

int64_t scope_follow_shift(struct scope_follow *f, uint32_t now_ms);
