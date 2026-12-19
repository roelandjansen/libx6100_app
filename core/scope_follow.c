// SPDX-License-Identifier: GPL-3.0-or-later
//
// Scope in CENTER mode: the spectrum follows the VFO at once (see scope_follow.h)
//

#include "core/scope_follow.h"

#include <string.h>

#define C_SCOPE_FOLLOW_MS	1000u	/* no rows of the new centre by then: drawn as they come */
#define C_SCOPE_MOVED_MS	300u	/* rows moved this recently by the same: the rig was first */

void scope_follow_reset(struct scope_follow *f)
{
	memset(f, 0, sizeof(*f));
}

void scope_follow_vfo(struct scope_follow *f, bool centre, uint64_t hz, uint32_t now_ms)
{
	const int64_t d = (int64_t)hz - (int64_t)f->vfo_hz;
	const bool had = f->have_vfo;

	f->have_vfo = true;
	f->vfo_hz = hz;
	if (!centre) {
		f->shift_hz = 0;
		return;
	}
	if (!had || d == 0 || !f->have_mid)
		return;
	// Wider than the view: another band or receiver, not a tap in it
	if ((uint64_t)(d < 0 ? -d : d) > f->span_hz) {
		f->shift_hz = 0;
		return;
	}
	// The rows already moved by as much just now: the rig tuned, its rows were first
	if (d == f->moved_hz && now_ms - f->moved_ms < C_SCOPE_MOVED_MS) {
		f->moved_hz = 0;
		return;
	}
	f->shift_hz += d;
	f->shift_ms = now_ms;
}

void scope_follow_row(struct scope_follow *f, bool centre, uint64_t low_hz, uint64_t high_hz, uint32_t now_ms)
{
	const uint64_t mid = low_hz / 2u + high_hz / 2u;
	const int64_t d = (int64_t)mid - (int64_t)f->mid_hz;
	const bool had = f->have_mid;
	int64_t left;

	f->have_mid = true;
	f->mid_hz = mid;
	f->span_hz = high_hz - low_hz;
	if (!centre) {
		f->shift_hz = 0;
		return;
	}
	if (!had || d == 0)
		return;
	if (f->shift_hz == 0) {
		// Not shifted: the rig moved first (its knob), the frequency may follow
		f->moved_hz = d;
		f->moved_ms = now_ms;
		return;
	}
	// Rows of the new centre: that much of the shift is done; past it (or the other
	// way) none is left
	left = f->shift_hz - d;
	if ((left > 0) != (f->shift_hz > 0) || left == 0)
		left = 0;
	f->shift_hz = left;
	f->shift_ms = now_ms;
}

int64_t scope_follow_shift(struct scope_follow *f, uint32_t now_ms)
{
	if (f->shift_hz != 0 && now_ms - f->shift_ms > C_SCOPE_FOLLOW_MS)
		f->shift_hz = 0;
	return f->shift_hz;
}
