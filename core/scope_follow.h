// SPDX-License-Identifier: GPL-3.0-or-later
//
// Scope in CENTER mode: the spectrum follows the VFO at once (2026-12-19).
//
// A tap on a signal set the frequency at once, but the rows of the old centre kept
// coming for a moment: the VFO line went to the signal and back to the middle when
// the rig's rows of the new centre arrived. On the rig the line stays in the middle
// and the spectrum moves.
//
// The rows are drawn by frequency against the VFO shown, as x6100_trx's remote head
// does: shift = VFO + offset - the rows' centre, where offset is the rig's own
// distance from the carrier to its rows' centre (0 with carrier point centre; the
// filter's centre with filter centre). The offset is taken when the rows' centre
// changed after the VFO did and then stood C_SCOPE_STABLE_MS (the rig caught up), so
// it does not matter in which order rows and frequency come (a first version counted
// the shift down per row: a drag still moved the line now and then, 2026-12-19).
// A shift wider than the view (another band, MAIN / SUB) is not drawn.
//

#pragma once

#include <stdbool.h>
#include <stdint.h>

struct scope_follow {

	//
	// The rig's distance from the carrier to its rows' centre
	//
	bool have_off;
	int64_t off_hz;

	//
	// What was seen last
	//
	bool centre;
	bool have_mid;
	uint64_t mid_hz;	// the rows' centre
	uint64_t span_hz;	// and width
	uint32_t mid_ms;	// the centre changed at
	bool have_vfo;
	uint64_t vfo_hz;
	uint32_t vfo_ms;	// changed at
};

//
// Feeding it; centre: the scope is in CENTER mode (anything else: no shift)
//

void scope_follow_reset(struct scope_follow *f);
void scope_follow_vfo(struct scope_follow *f, bool centre, uint64_t hz, uint32_t now_ms);
void scope_follow_row(struct scope_follow *f, bool centre, uint64_t low_hz, uint64_t high_hz, uint32_t now_ms);

//
// The shift to draw the rows with now: drawn centre = the rows' centre + shift
//

int64_t scope_follow_shift(struct scope_follow *f, uint32_t now_ms);
