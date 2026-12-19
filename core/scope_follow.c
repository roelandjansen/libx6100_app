// SPDX-License-Identifier: GPL-3.0-or-later
//
// Scope in CENTER mode: the spectrum follows the VFO at once (see scope_follow.h)
//

#include "core/scope_follow.h"

#include <string.h>

#define C_SCOPE_STABLE_MS	500u	/* rows of one centre this long after the VFO moved: caught up */

void scope_follow_reset(struct scope_follow *f)
{
	memset(f, 0, sizeof(*f));
}

// The offset from the first rows and VFO, again whenever the rig caught up
static void learn(struct scope_follow *f, uint32_t now_ms)
{
	if (!f->have_vfo || !f->have_mid)
		return;
	if (!f->have_off || ((int32_t)(f->mid_ms - f->vfo_ms) >= 0 && now_ms - f->mid_ms >= C_SCOPE_STABLE_MS)) {
		f->off_hz = (int64_t)f->mid_hz - (int64_t)f->vfo_hz;
		f->have_off = true;
	}
}

void scope_follow_vfo(struct scope_follow *f, bool centre, uint64_t hz, uint32_t now_ms)
{
	if (!centre && f->centre)
		f->have_off = false;	/* back in CENTER: the offset taken again */
	f->centre = centre;
	if (!f->have_vfo || hz != f->vfo_hz) {
		f->have_vfo = true;
		f->vfo_hz = hz;
		f->vfo_ms = now_ms;
	}
	learn(f, now_ms);
}

void scope_follow_row(struct scope_follow *f, bool centre, uint64_t low_hz, uint64_t high_hz, uint32_t now_ms)
{
	const uint64_t mid = low_hz / 2u + high_hz / 2u;

	if (!centre && f->centre)
		f->have_off = false;
	f->centre = centre;
	f->span_hz = high_hz - low_hz;
	if (!f->have_mid || mid != f->mid_hz) {
		f->have_mid = true;
		f->mid_hz = mid;
		f->mid_ms = now_ms;
	}
	learn(f, now_ms);
}

int64_t scope_follow_shift(struct scope_follow *f, uint32_t now_ms)
{
	int64_t s;

	learn(f, now_ms);
	if (!f->centre || !f->have_off)
		return 0;
	s = (int64_t)f->vfo_hz + f->off_hz - (int64_t)f->mid_hz;
	// Wider than the view: another band or receiver, the rows drawn as they are
	if ((uint64_t)(s < 0 ? -s : s) > f->span_hz)
		return 0;
	return s;
}
