// SPDX-License-Identifier: GPL-3.0-or-later
//
// D-STAR access repeaters (core addition 79, 2026-12-16): the repeater the rig keys into
// (R1) with the frequency, duplex and offset it is reached on, learned from the rig while
// it sits on one (DR mode or by hand), so a client can pick it again: the rig to its VFO
// (07, DR left), the frequency, DV, the duplex and offset, then R1 / R2. The rig's own
// repeater list cannot be read or chosen over CI-V; R1 alone (1F 01) leaves the rig on
// its old frequency.
//

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/dv.h"

struct radio_state;

#define DV_ACCESS_N	12

struct dv_access {
	char rpt[DV_FIELD + 1];	/* "PI1UTR B", as R1 */
	uint64_t freq_hz;	/* what the rig receives on (the repeater's output) */
	int duplex;		/* 1 DUP-, 2 DUP+ */
	uint32_t offset_hz;
};

struct dv_access_book {
	struct dv_access e[DV_ACCESS_N];
	int n;
};

//
// What the rig sits on now: MAIN (rx[0], the IC-9700 transmits there) in DV, R1 a
// repeater with a module, DUP- or DUP+ with its offset (the TX band's, addition 46).
// False otherwise: simplex (a hotspot, or R1 left from before while tuning) is not learned
//

bool dv_access_from(const struct radio_state *st, struct dv_access *out);

//
// MAIN is the selected receiver (or the rig has one receiver): only then are the duplex
// read (0F / 0C) and a pick's 07 MAIN's, also where rx[0] is MAIN always (Command29). The IC-9700
// transmits DV on MAIN; with SUB selected a pick is refused ("select MAIN first")
//

bool dv_access_main_selected(const struct radio_state *st);

//
// To the front of the book (a repeater once: its frequency, duplex and offset replaced),
// the oldest dropped when full; true when the book changed
//

bool dv_access_add(struct dv_access_book *b, const struct dv_access *a);

//
// One line for a list: "PI1UTR B  430.4750 -7.6"
//

void dv_access_text(const struct dv_access *a, char *out, size_t size);

//
// The book as "PI1UTR B:430475000:-:7600000,..." (state files), and back
//

void dv_access_format(const struct dv_access_book *b, char *out, size_t size);
void dv_access_parse(struct dv_access_book *b, const char *text);
