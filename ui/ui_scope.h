// SPDX-License-Identifier: GPL-3.0-or-later
//
// Spectrum and waterfall, drawn straight into RGB565 canvas buffers
//

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

#include "core/scope_follow.h"
#include "model/radio_state.h"

typedef void (*ui_scope_tap_cb)(uint64_t hz, void *ud);
typedef void (*ui_scope_drag_cb)(int steps, void *ud);

struct ui_scope_cfg {
	int32_t w;
	int32_t spec_h;
	int32_t wf_h;
	const lv_font_t *font;
	ui_scope_tap_cb on_tap;
	ui_scope_drag_cb on_drag;
	void *ud;
	int32_t drag_px_per_step;
	int32_t wf_line_h;
};

struct ui_scope {
	struct ui_scope_cfg cfg;
	lv_obj_t *spec;
	lv_obj_t *wf;
	lv_obj_t *l_low;
	lv_obj_t *l_mid;
	lv_obj_t *l_high;
	uint16_t *spec_buf;
	uint16_t *wf_buf;
	uint16_t palette[256];

	//
	// Last row and passband
	//
	uint64_t low_hz;
	uint64_t high_hz;
	uint64_t vfo_hz;
	uint64_t pb_lo;
	uint64_t pb_hi;
	uint8_t level[2048];
	bool have_row;

	//
	// CENTER mode: the rows drawn shifted by the frequency change until the rig's rows of
	// the new centre come (core/scope_follow.h, 2026-12-19)
	//
	struct scope_follow follow;
	bool centre;
	int64_t shift_hz;	/* drawn with now */
	int64_t label_shift;	/* the edge labels were set with */

	//
	// Markers as on x6100_trx (2026-11-18): the active receiver / VFO, the other one, TX;
	// dashed lines with a lettered tag; outside the view << / >> at that edge. None set:
	// the plain VFO line as before
	//
	struct ui_scope_marker {
		bool on;
		uint64_t hz;
		uint32_t color;
		char tag;
	} mark[3];
	bool marks_set;
	lv_obj_t *l_tag[3];
	lv_obj_t *l_arrow[3];
	lv_obj_t *wf_line[3];	/* the markers through the waterfall, for a while after a change */
	uint32_t wf_until;	/* lv_tick_get() until then (0 none) */

	//
	// Touch
	//
	int32_t press_x;
	int32_t drag_acc;
	bool dragging;
};

int ui_scope_create(struct ui_scope *sc, lv_obj_t *parent, const struct ui_scope_cfg *cfg);
void ui_scope_destroy(struct ui_scope *sc);
void ui_scope_push(struct ui_scope *sc, const struct radio_scope_row *row, int amp_max);
void ui_scope_set_passband(struct ui_scope *sc, uint64_t vfo_hz, const char *mode, int width_hz);
void ui_scope_set_markers(struct ui_scope *sc, const struct ui_scope_marker mark[3]);
void ui_scope_set_centre(struct ui_scope *sc, bool centre);
