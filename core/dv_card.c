// SPDX-License-Identifier: GPL-3.0-or-later
//
// The D-STAR caller card. See dv_card.h.
//

#include "core/dv_card.h"

#include <stdio.h>
#include <string.h>

#include "model/radio_state.h"

// A field without its trailing spaces
static void trim(char *out, size_t size, const char *in)
{
	size_t n;

	snprintf(out, size, "%s", in);
	for (n = strlen(out); n > 0 && out[n - 1] == ' '; n--)
		out[n - 1] = '\0';
}

static bool heard(const struct radio_state *st)
{
	return st->dv.rx_valid && st->dv.rx_seq != 0 && st->dv.rx_seen;
}

static bool receiving(const struct radio_state *st)
{
	return st->dv.rx_status.valid && (st->dv.rx_status.value & (RADIO_DV_RX_VOICE | RADIO_DV_RX_SIGNAL)) != 0;
}

bool dv_card_make(const struct radio_state *st, dv_card_t *out)
{
	char call[9];
	char note[5];
	size_t n;

	memset(out, 0, sizeof(*out));
	out->tx_kind = DV_NONE;
	if (!heard(st))
		return false;

	trim(call, sizeof(call), st->dv.rx_call);
	trim(note, sizeof(note), st->dv.rx_note);
	snprintf(out->call, sizeof(out->call), "%s%s%s", call, note[0] != '\0' ? " /" : "", note);
	out->receiving = receiving(st);
	if (st->dv.rx_msg_valid)
		trim(out->msg, sizeof(out->msg), st->dv.rx_msg);
	trim(out->r1, sizeof(out->r1), st->dv.rx_r1);
	trim(out->ur, sizeof(out->ur), st->dv.rx_ur);

	// The position only when it is the caller's own (PA3XYZ or PA3XYZ-7)
	n = strlen(call);
	if (st->dv.gps_valid && n > 0 && strncmp(st->dv.gps_call, call, n) == 0 &&
			(st->dv.gps_call[n] == '\0' || st->dv.gps_call[n] == '-')) {
		out->pos_valid = true;
		dv_coord(st->dv.gps_lat, true, out->lat, sizeof(out->lat));
		dv_coord(st->dv.gps_lon, false, out->lon, sizeof(out->lon));
		snprintf(out->locator, sizeof(out->locator), "%s", st->dv.gps_locator);
		if (st->dv.my_pos_valid) {
			dv_distance(st->dv.my_lat, st->dv.my_lon, st->dv.gps_lat, st->dv.gps_lon, &out->km, &out->bearing);
			out->dist_valid = true;
		}
	}

	if (st->dv.tx_valid)
		out->tx_kind = dv_route_text(st->dv.ur, st->dv.r1, st->dv.r2, out->tx, sizeof(out->tx));
	return true;
}

bool dv_card_due(dv_card_timer_t *t, const struct radio_state *st, int64_t now_ms, int hold_s)
{
	const bool rx = receiving(st);
	const bool fresh = t->started && st->dv.rx_seq != t->seq;

	if (hold_s > 0 && heard(st)) {
		if ((rx && !t->was_rx) || fresh)
			t->on = true;
		if (t->on && (rx || fresh))
			t->until_ms = now_ms + (int64_t)hold_s * 1000;
	}
	t->started = true;
	t->was_rx = rx;
	t->seq = st->dv.rx_seq;
	return hold_s > 0 && t->on && now_ms < t->until_ms && heard(st);
}

void dv_card_close(dv_card_timer_t *t)
{
	t->on = false;
	t->until_ms = 0;
}
