// SPDX-License-Identifier: GPL-3.0-or-later
//
// The D-STAR caller card (core addition 78, 2026-12-16): what a client shows for a few
// seconds when a caller is heard while connected, as the IC-9700's own RX pop-up. The
// same fields and the same timing for the app, wfba2 and x6100_trx; each draws it its own
// way (fonts, capitals, where on the screen).
//

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "core/dv.h"

struct radio_state;

// How long the card stays after the transmission ends, by default (seconds)
#define DV_CARD_HOLD_S	10

typedef struct
{
	//
	// The caller
	//
	char call[16];		/* "PJ4NX /705": the call and its note, trimmed */
	bool receiving;		/* the RX status: voice or signal now */
	char msg[21];		/* its message, "" none */

	//
	// Its own GPS position (PA3XYZ or PA3XYZ-7: not another station's from before)
	//
	bool pos_valid;
	char lat[24];		/* dv_coord: "12 09.630N" */
	char lon[24];		/* "068 12.940W" */
	char locator[7];	/* "" none */
	bool dist_valid;	/* the rig's own position known: distance and bearing from it */
	double km;
	int bearing;		/* degrees from north */

	//
	// The route the rig transmits with (dv_route_text), and the caller's repeater / UR
	//
	enum dv_route tx_kind;	/* DV_NONE: not known */
	char tx[64];		/* "Gateway CQ via PI1UTR B" */
	char r1[9];
	char ur[9];
} dv_card_t;

typedef struct
{
	bool started;
	bool was_rx;
	bool on;		/* this transmission's card, not closed by hand */
	uint32_t seq;
	int64_t until_ms;
} dv_card_timer_t;

//
// The card's fields from the state; false when no caller was heard while connected (the
// rig keeps its last caller from before the connect: not shown)
//

bool dv_card_make(const struct radio_state *st, dv_card_t *out);

//
// Whether the card shows now, called on every update with the client's clock: it opens on
// a receive start or a new caller (heard while connected) and stays till hold_s seconds
// after the last pass that saw the rig receiving; hold_s 0: never. dv_card_close: closed
// by hand (a key, a tap) till the next transmission
//

bool dv_card_due(dv_card_timer_t *t, const struct radio_state *st, int64_t now_ms, int hold_s);
void dv_card_close(dv_card_timer_t *t);
