// SPDX-License-Identifier: GPL-3.0-or-later
//
// Operating screen (LVGL), portrait, laid out after the X6100's own
// screen: status bar, analog meter, frequency, mode line, spectrum,
// waterfall, bottom bar with PTT.
//
// The UI reaches the radio only through struct ui_ops, so the same code
// runs against a session (ui_session.c) or a host preview with made-up
// data. All calls on the UI thread.
//

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"

#include "core/session.h"
#include "model/radio_state.h"

struct rig_def;

//
// Radio access for the UI
//

struct ui_ops {
	void *ctx;

	//
	// Snapshots
	//
	void (*get_state)(void *ctx, struct radio_state *out);
	void (*get_info)(void *ctx, struct session_info *out);
	bool (*get_scope_row)(void *ctx, struct radio_scope_row *out);
	const struct rig_def *(*get_rig)(void *ctx);

	//
	// Receive controls
	//
	int (*set_freq)(void *ctx, uint64_t hz);
	int (*tune)(void *ctx, int steps);
	int (*set_mode)(void *ctx, int mode_num, int data, int filter);
	int (*set_value)(void *ctx, const char *type, int value);
	int (*set_other_freq)(void *ctx, uint64_t hz);	/* split TX: VFO B / the other receiver; NULL: not offered */
	int (*get_value)(void *ctx, const char *type);	/* ask the rig once; the answer lands in the state */
	// The same for one receiver (Command29 rigs: the receiver byte; 2026-11-22). NULL: not offered
	int (*set_value_rx)(void *ctx, const char *type, int rx, int value);
	int (*get_value_rx)(void *ctx, const char *type, int rx);
	int (*set_span)(void *ctx, uint32_t half_span_hz);
	void (*set_step)(void *ctx, uint32_t hz);
	uint32_t (*get_step)(void *ctx);
	void (*set_lock)(void *ctx, bool locked);
	bool (*get_lock)(void *ctx);
	void (*set_volume)(void *ctx, uint8_t volume);
	void (*set_rx_gain)(void *ctx, unsigned int pct);	/* RX audio after the volume, 100-1600 %; NULL: none (2026-12-12) */

	//
	// TX
	//
	int (*ptt)(void *ctx, int on);
	int (*ptt_heartbeat)(void *ctx);
	int (*atu_tune)(void *ctx);

	//
	// The rig on / off (CI-V 18 01 / 18 00; also in standby, when the rig keeps its LAN)
	//
	int (*power)(void *ctx, int on);

	//
	// TX test tone in place of the mic (1 kHz, -6 dBFS); NULL: not offered
	//
	void (*test_tone)(void *ctx, int on);

	//
	// Two-channel RX audio: AUDIO_ROUTE_* (auto, main or sub on both); NULL: not offered
	//
	void (*audio_route)(void *ctx, int route);

	//
	// Mute: silence in place of the mic (the VOL tap); a rig file command without a
	// value (VFO A / B Select). NULL: not offered
	//
	void (*tx_mute)(void *ctx, int on);
	int (*send_cmd)(void *ctx, const char *type);

	//
	// Band stacking register (core addition 39): read one (1A 01 band 01), the latest
	// answer and its sequence number (changes with each answer). NULL: not offered
	//
	int (*read_band_stack)(void *ctx, int bsr);
	bool (*get_band_stack)(void *ctx, struct radio_band_stack *out, uint32_t *seq);
	// The registers 1-3 of a band (core addition 57): read one, all three as last read (any
	// band: compare out[].bsr) and their count. NULL: not offered
	int (*read_band_stack_reg)(void *ctx, int bsr, int reg);
	uint32_t (*get_band_stack_regs)(void *ctx, struct radio_band_stack out[3]);
	// Addition 61: a register's tone and duplex set on the selected receiver, after its
	// frequency and mode. NULL: not offered
	int (*band_stack_apply)(void *ctx, const struct radio_band_stack *b);
	// Addition 64: D-STAR UR / R1 / R2 set (core/dv.h builds them). NULL: not offered
	int (*set_dv_tx)(void *ctx, const char *ur, const char *r1, const char *r2);
};

//
// TrueType font data supplied by the platform (kept by the caller for the
// lifetime of the UI)
//

struct ui_font_data {
	const void *ttf;
	size_t len;
	const void *mono;	/* a monospace font (2026-12-08), used for all text; NULL: ttf */
	size_t mono_len;
};

//
// Lifecycle
//

//
// inset_top / inset_bottom: rows covered by the status and navigation bars
//

int ui_create(lv_display_t *disp, const struct ui_ops *ops, const struct ui_font_data *font,
		int32_t inset_top, int32_t inset_bottom);
void ui_destroy(void);

//
// Once per frame, before lv_timer_handler(): pull snapshots, update widgets
//

void ui_poll(void);

// The D-STAR routes (2026-12-10): as a long press on the mode in DV (a front panel key)
void ui_dv_routes_open(void);
void ui_dv_details_open(void);	/* the D-STAR details (a tap on the DV lines; 2026-12-14) */

//
// Platform events
//

void ui_set_volume(uint8_t volume);
void ui_set_rx_gain(unsigned int pct);	/* the RX gain in use, as the Volume popup shows it (2026-12-12) */
void ui_volume_open(void);	/* the VOL long press: Volume, and RX gain where the ops have it */
void ui_fdv_menu_open(void);	/* FreeDV RADE and Reporter (core additions 91 / 92): the menu, as from the Mode list */
void ui_c4fm_menu_open(void);	/* C4FM (core additions 96, 98): the menu, as from the Mode list */
void ui_c4fm_txset_open(void);	/* how it goes out, and TEST TX */
void ui_c4fm_heard_open(void);	/* its stations heard */
void ui_release_ptt(void);
void ui_ops_from_session(struct ui_ops *ops, struct session *s);
void ui_set_ctx(void *ctx);	/* a new session for the same screen (reconnect) */

// The file the steps are kept in (the app's own data directory); before ui_create
void ui_set_state_path(const char *path);
// Where C4FM recordings go (2027-01-03): the host sends on what appears there. Before ui_create; none:
// not in the menu
void ui_set_rec_dir(const char *dir);
// The rig the FreeDV settings are of (2026-12-26): its server and port. Before ui_create
void ui_set_fdv_rig(const char *rig);
