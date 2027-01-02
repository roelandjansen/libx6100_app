// SPDX-License-Identifier: GPL-3.0-or-later
//
// Operating screen, portrait. Sizes are designed for a 480 pixel wide
// screen and scaled to the display width; text is rendered from the
// platform's TrueType font at the scaled sizes.
//

#include "ui/ui.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/audio_rx.h"
#include "core/dv.h"
#include "core/dv_access.h"
#include "core/dv_card.h"
#include "core/c4fm.h"
#include "core/c4fm_tx.h"
#include "core/fdv.h"
#include "core/fdv_reporter.h"
#include "core/fdv_rig.h"
#include "core/rig.h"
#include "core/rigfile.h"
#include "ui/ui_chooser.h"
#include "ui/ui_meter.h"
#include "ui/ui_scope.h"

#define C_DESIGN_W	480
#define C_METER_W	340
#define C_METER_H	200
#define C_KEYPAD_HOLD_MS	700	/* a hold on F-INP or the digits opens the keypad */

//
// Colours (X6100 operating screen)
//
#define C_BG		0x0a0e14
#define C_PANEL		0x161c26
#define C_TEXT		0xe8ecf0
#define C_DIM		0x8a96a6
#define C_ACCENT	0x4fc3f7
#define C_RED		0xff5252
#define C_GREEN		0x66bb6a
#define C_AMBER		0xffb74d
#define C_FREQ		0xffffff

//
// Tuning steps offered (the rig's own step command is not used for this,
// as wfview: the step is a client setting)
//
static const uint32_t C_STEPS[] = { 1, 10, 50, 100, 500, 1000, 2500, 5000, 6250, 8333, 9000, 10000, 12500,
	25000, 100000 };
#define C_N_STEPS	(sizeof(C_STEPS) / sizeof(C_STEPS[0]))
#define C_MODE_STEPS	32	/* modes (rig file numbers) with a step of their own */

// The rig-name menu lines
enum { MENU_POWER_ON, MENU_POWER_OFF, MENU_AUDIO, MENU_N };

#define C_SUB		0x80deea	/* the other receiver (dual watch) */

static struct {
	struct ui_ops ops;
	float scale;
	int32_t w;
	int32_t h;

	//
	// Fonts
	//
	lv_font_t *f_small;
	lv_font_t *f_med;
	lv_font_t *f_large;
	lv_font_t *f_freq;
	lv_font_t *f_tiny;	/* the AGC row when even f_small does not fit (2026-12-17) */
	lv_font_t *f_agc_row;	/* the font the AGC row has now */
	uint32_t agc_mask;	/* its visible tags when that was worked out */

	//
	// Status bar
	//
	lv_obj_t *l_rxtx;
	lv_obj_t *l_ovf;		/* OVF (2026-12-24): the rig's ADC overflow, held 2 s; empty otherwise */
	uint32_t ovf_seen;		/* lv_tick_get() an overflow was last read, 0 never */
	lv_obj_t *l_vfo;
	lv_obj_t *l_model;
	lv_obj_t *l_link;

	//
	// Meter
	//
	struct ui_meter *vu;
	struct ui_font_data font;

	//
	// Frequency and mode lines
	//
	lv_obj_t *l_freq;
	lv_obj_t *l_mode;
	struct dv_book dv_book;		/* D-STAR: repeaters, reflectors, calls used (2026-12-10) */
	struct dv_book dv_pins;		/* D-STAR: pinned by a long press in the route list, shown first, never pushed out (2026-12-14) */
	char dv_learned[3][DV_FIELD + 1];	/* UR / R1 / R2 last learned from */
	struct dv_access_book dv_access;	/* D-STAR: access repeaters with frequency and shift, learned (addition 79, 2026-12-16) */
	struct dv_access dva_go;		/* one picked: the rest after the rig left DR */
	uint32_t dva_go_at;		/* lv tick for that step, 0 none */
	uint32_t dva_quiet_until;	/* lv tick: no access repeater learned till then (a pick on its way) */
	lv_obj_t *l_filter;
	lv_obj_t *l_step;
	lv_obj_t *l_agc;
	lv_obj_t *l_tone;	/* in FM in place of AGC: TONE / TSQL and its frequency (2026-12-06) */
	lv_obj_t *l_att;
	lv_obj_t *l_pre;
	lv_obj_t *l_split;
	lv_obj_t *l_ant;

	//
	// Scope
	//
	struct ui_scope scope;
	lv_obj_t *l_scope_mode;

	//
	// Bottom bar
	//
	lv_obj_t *b_lock;
	lv_obj_t *l_lock;
	lv_obj_t *b_tune;
	lv_obj_t *l_tune;
	lv_obj_t *b_vol;
	lv_obj_t *l_vol;
	lv_obj_t *b_ptt;
	lv_obj_t *l_ptt;

	//
	// Not connected overlay
	//
	lv_obj_t *overlay;
	lv_obj_t *l_overlay;
	lv_obj_t *b_power_on;	/* in the overlay: the rig on while it gives no state */
	bool power_on_sent;	/* tapped: "switching on" until the rig answers */

	//
	// The mic peak on the PTT button while keyed, held 0.5 s
	//
	double tx_hold_db;
	uint32_t tx_hold_t;

	//
	// Dual watch (2026-11-15, step 1): DW in the AGC row, the other receiver on a line
	// over the top of the spectrum while it is on, the audio route from the menu
	//
	lv_obj_t *l_dw;
	lv_obj_t *l_sub;	/* the other receiver; a tap makes it the active one (step 2) */
	lv_obj_t *l_active;	/* MAIN / SUB on the big frequency: the active receiver */
	lv_obj_t *l_band_dn;	/* << and >> above < and >: a band down / up (2026-11-21) */
	lv_obj_t *l_band_up;
	lv_obj_t *l_finp;		/* F-INP: the keypad (2026-12-11) */
	uint32_t hold_tick;		/* the press on F-INP or the digits: since when, */
	bool hold_done;			/* and that it opened the keypad */
	lv_obj_t *l_txf;	/* SPLIT TX n.nnn.nnn mode on the scope, top left, with split (2026-11-20) */
	lv_obj_t *l_dvrx;	/* DV received: caller, UR, RPT1, message, bottom left of the scope (2026-12-11) */
	lv_obj_t *l_dvtx;	/* DV: the route the rig transmits with, above the received lines (2026-12-14) */
	lv_obj_t *l_fdv;	/* FreeDV RADE (core addition 91): its state over the spectrum while it runs (2026-12-24) */
	bool fdv_v1;		/* FreeDV: RADE V1 chosen (V2 otherwise) */
	int fdv_rx;		/* FreeDV: 0 MAIN, 1 SUB */
	bool fdv_keep;		/* FreeDV: Remember: Receive and TX RADE kept too (2026-12-25) */
	lv_obj_t *l_c4fm;	/* C4FM (core addition 96): its state over the spectrum while it runs (2027-01-02) */
	int c4fm_rx;		/* C4FM: 0 MAIN, 1 SUB */
	bool c4fm_keep;		/* C4FM: Remember */
	size_t c4fm_heard_n;	/* C4FM: lines in the heard list shown */
	uint32_t dvrx_seq;	/* the caller shown (radio_state dv.rx_seq) */
	uint32_t dvrx_from;	/* lv_tick_get() it was last heard */

	//
	// The D-STAR caller card (core addition 78, 2026-12-16): over the top left of the
	// spectrum for a while when a caller is heard, as the IC-9700's own pop-up; a tap closes it
	//
	lv_obj_t *dvc;
	lv_obj_t *dvc_call;
	lv_obj_t *dvc_st;
	lv_obj_t *dvc_body;
	lv_obj_t *dvc_tx;
	lv_obj_t *dvc_rpt;
	dv_card_timer_t dvc_timer;
	uint32_t rxsel_next;	/* next ask of VFO Main/Sub Band */
	int route;		/* the choice in C_ROUTES: 0 the selected receiver (follows it), else AUDIO_ROUTE_* + 1 */
	int route_sent;		/* AUDIO_ROUTE_* as last sent to the session, the new session starts at AUTO */
	int menu[MENU_N];	/* the rig-name menu as shown: MENU_* per line */

	//
	// Last snapshots
	//
	struct radio_state st;
	struct session_info info;
	struct radio_scope_row row;
	uint32_t row_seq;
	bool have_row;
	uint8_t volume;
	unsigned int rx_gain;	/* %, 100-1600: the Volume popup's RX gain (2026-12-12) */
	bool muted;		/* the VOL tap: RX silent, silence in place of the mic */
	bool vfo_b[2];		/* VFO B selected, per receiver (main, sub: the IC-9700 has A / B on each); from the app, the rig gives no read-back */
	lv_obj_t *l_utc;	/* UTC date and time in the status bar */
	int32_t link_w;		/* the latency label's width: "9999 ms", so the UTC beside it stays put */
	uint32_t aud_pk;	/* audio packets as last seen, and when they last moved */
	uint32_t aud_t;
	uint32_t aud_dl;	/* ... and those dropped as late, when they last moved: LATE */
	uint32_t aud_dl_t;
	bool ptt_was;		/* our PTT as last seen, and when we let it go: the display back to RX at once */
	uint32_t ptt_release_t;
	bool tuning_was;	/* the rig tuning, last seen: after it the SWR stays C_TUNE_HOLD_MS (2026-11-21) */
	uint32_t tune_hold_t;
	double tune_swr;	/* the last SWR while transmitting */
	bool tune_asked;	/* our ATU tune sent: the TX that ends next is the tune (a short one can fall between two polls of the tuner state) */
	uint32_t tune_asked_t;
	bool meter_tx_was;
	uint32_t ovr_prev;	/* overrun frames a second ago: NO OUTPUT */
	uint32_t ovr_t;
	bool no_output;
	uint32_t mode_step[C_MODE_STEPS];	/* the step kept per mode (0 none) */
	int last_mode;		/* the mode the step last followed, -1 none (a new session: apply again) */
	uint32_t last_step;	/* the step last chosen, for a mode without its own (0 none) */
	uint64_t band_hz[RIG_MAX_BANDS];	/* the last frequency per band (the rig file's) */
	struct radio_mode band_mode[RIG_MAX_BANDS];	/* and the mode there (2026-12-03) */
	/* A band stacking register read waiting for its answer (core addition 39) */
	bool bw_active;
	int bw_band;
	int bw_bsr;
	uint32_t bw_seq;
	uint32_t bw_from;	/* lv_tick_get() of the read */
	/* The band last gone to and its frequency: the rig's band stacking register can hold a
	 * frequency outside the rig file's band (70 cm at 440+), << / >> then went there again */
	int went_band;
	uint64_t went_hz;
	/* The register list of a band waiting for its three answers (core addition 57) */
	bool rl_active;
	int rl_band;
	int rl_bsr;
	uint32_t rl_from;	/* lv_tick_get() of the reads */
	struct radio_band_stack rl[3];	/* as shown in the list */
	lv_obj_t *l_left;	/* the arrows beside the frequency */
	lv_obj_t *l_right;
	lv_obj_t *l_band;	/* the band button in the mode row */
	lv_obj_t *l_sql;	/* SQL in the AGC row */
	lv_obj_t *l_pwr;	/* PWR n % beside the meter: a tap, the RF power slider (2026-11-20) */
	lv_obj_t *l_supply;	/* Vd / Id at the meter's top left, as PWR at its right (2026-12-13) */
	bool ptt_held;

	// The tuner asked often for a while after a press (ATU in / out, tune): atu_*
	uint32_t atu_from;	/* lv_tick_get() of the press */
	uint32_t atu_until;	/* asked until then (0 none) */
	uint32_t atu_next;	/* next ask */
	bool atu_tune;		/* a tune: ends early once the rig no longer reports TUNING */
} G;

static int32_t U(float v)
{
	return (int32_t)lrintf(v * G.scale);
}

static bool other_freq(uint64_t *hz);	/* the other receiver / VFO (below) */
static const struct radio_mode *other_mode(void);
static int agc_rx(void);	/* the receiver the AGC row is about (below) */
static const struct radio_value *fw_shown(void);	/* the filter width shown (below) */
static const struct radio_value *rx_shown(const char *type, size_t off, const struct radio_value *rig_wide);
#define SQL_SHOWN() rx_shown("Squelch", offsetof(struct radio_rx, squelch), &G.st.squelch)

//
// Formatting
//

static void fmt_freq(char *buf, size_t size, uint64_t hz)
{
	const unsigned int mhz = (unsigned int)(hz / 1000000u);
	const unsigned int khz = (unsigned int)(hz / 1000u % 1000u);
	const unsigned int h = (unsigned int)(hz % 1000u);

	snprintf(buf, size, "%u.%03u.%03u", mhz, khz, h);
}

static void fmt_step(char *buf, size_t size, uint32_t hz)
{
	if (hz >= 1000u && hz % 1000u == 0) {
		snprintf(buf, size, "STEP %uk", (unsigned int)(hz / 1000u));
	} else if (hz >= 1000u) {
		char k[16];
		size_t n;

		// kHz with up to three decimals (6.25k, 8.333k), trailing zeros trimmed
		snprintf(k, sizeof(k), "%.3f", (double)hz / 1000.0);
		n = strlen(k);
		while (n > 0 && k[n - 1] == '0')
			k[--n] = '\0';
		if (n > 0 && k[n - 1] == '.')
			k[--n] = '\0';
		snprintf(buf, size, "STEP %sk", k);
	} else {
		snprintf(buf, size, "STEP %u", (unsigned int)hz);
	}
}

// The step in the mode row (2026-12-08): the value and its unit, "1 Hz", "100 Hz",
// "12.5 kHz", right-aligned so the unit stays put as the value changes
static void fmt_step_row(char *buf, size_t size, uint32_t hz)
{
	char k[24];

	fmt_step(k, sizeof(k), hz);	/* "STEP 12.5k" / "STEP 100" */
	if (hz >= 1000u)
		snprintf(buf, size, "%.*s kHz", (int)(strlen(k + 5) - 1), k + 5);
	else
		snprintf(buf, size, "%s Hz", k + 5);
}

static void fmt_span(char *buf, size_t size, int mode, int half_span)
{
	const char *m = mode == 0 ? "CENTER" : (mode == 1 ? "FIXED" : "SCROLL");

	if (half_span >= 1000)
		snprintf(buf, size, "%s \xc2\xb1%dk", m, half_span / 1000);
	else
		snprintf(buf, size, "%s \xc2\xb1%d", m, half_span);
}

//
// Widget helpers
//

static lv_obj_t *box(lv_obj_t *parent, int32_t h, uint32_t bg)
{
	lv_obj_t *o = lv_obj_create(parent);

	lv_obj_remove_style_all(o);
	lv_obj_set_size(o, LV_PCT(100), h);
	lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
	lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
	lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
	return o;
}

static lv_obj_t *row(lv_obj_t *parent, int32_t h)
{
	lv_obj_t *o = box(parent, h, C_BG);

	lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(o, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	return o;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *f, uint32_t color, const char *txt)
{
	lv_obj_t *l = lv_label_create(parent);

	lv_obj_set_style_text_font(l, f, 0);
	lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
	lv_label_set_text(l, txt);
	return l;
}

//
// Labels in a row that change text (AGC FAST / MID / SLOW, ATT OFF / -20 dB, PRE, SQL):
// a fixed width, the widest text they show, the text centred, so the row does not shift
// when one changes (2026-11-22). set_text_fixed widens one once for a text not foreseen
// (a rig's own attenuator name), never narrows it
//

static int32_t text_w(const lv_font_t *f, const char *s)
{
	lv_point_t sz;

	lv_text_get_size(&sz, s, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
	return sz.x;
}

static void fix_width(lv_obj_t *l, const lv_font_t *f, const char *const *cands, size_t n)
{
	int32_t w = 0;
	size_t i;

	for (i = 0; i < n; i++)
		if (text_w(f, cands[i]) > w)
			w = text_w(f, cands[i]);
	lv_obj_set_width(l, w + 2);
	lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
}

static void set_text_fixed(lv_obj_t *l, const char *txt)
{
	const int32_t w = text_w(lv_obj_get_style_text_font(l, 0), txt) + 2;

	if (strcmp(lv_label_get_text(l), txt) != 0)
		lv_label_set_text(l, txt);
	if (w > lv_obj_get_style_width(l, 0))
		lv_obj_set_width(l, w);
}

//
// The AGC row's tags (AGC / TONE, ATT, PRE, DW, SQL, SPLIT, ANT): each a fixed width, the
// widest text it shows, right-aligned. On a rig that has them all (IC-785x: ANT1 IO-A, DW,
// SQL) they did not fit at f_med and ran into each other, cut at both ends (2026-12-17):
// the row takes the largest of f_med / f_small / f_tiny with which the visible tags fit
//

struct agc_tag {
	lv_obj_t **l;
	const char *const *cands;
	size_t n;
};

static const char *const C_AGC_AGC[] = { "AGC FAST", "AGC  MID", "AGC SLOW", "AGC AUTO", "AGC  OFF" };
static const char *const C_AGC_TONE[] = { "TONE OFF", "TONE 254.1", "TSQL 254.1", "DTCS(T)", "T/TSQL" };
static const char *const C_AGC_ATT[] = { "ATT OFF", "ATT -20 dB", "ATT N/A" };
static const char *const C_AGC_PRE[] = { "PRE OFF", "PRE 2" };
static const char *const C_AGC_DW[] = { "DW" };
static const char *const C_AGC_SQL[] = { "SQL OFF", "SQL 100" };
static const char *const C_AGC_SPLIT[] = { "SPLIT", "DUP+", "DUP-" };
static const char *const C_AGC_ANT[] = { "ANT1", "ANT4 RX", "ANT4 IO-B" };

#define AGC_TAG(obj, c) { &(obj), (c), sizeof(c) / sizeof((c)[0]) }

static const struct agc_tag C_AGC_TAGS[] = {
	AGC_TAG(G.l_agc, C_AGC_AGC), AGC_TAG(G.l_tone, C_AGC_TONE), AGC_TAG(G.l_att, C_AGC_ATT),
	AGC_TAG(G.l_pre, C_AGC_PRE), AGC_TAG(G.l_dw, C_AGC_DW), AGC_TAG(G.l_sql, C_AGC_SQL),
	AGC_TAG(G.l_split, C_AGC_SPLIT), AGC_TAG(G.l_ant, C_AGC_ANT),
};

#define AGC_N_TAGS (sizeof(C_AGC_TAGS) / sizeof(C_AGC_TAGS[0]))

// Every tag in font f: its fixed width (a wider text it shows since kept), right-aligned
static void agc_row_font(lv_font_t *f)
{
	for (size_t i = 0; i < AGC_N_TAGS; i++) {
		lv_obj_t *l = *C_AGC_TAGS[i].l;
		const int32_t now = text_w(f, lv_label_get_text(l)) + 2;

		lv_obj_set_style_text_font(l, f, 0);
		fix_width(l, f, C_AGC_TAGS[i].cands, C_AGC_TAGS[i].n);
		if (now > lv_obj_get_style_width(l, 0))
			lv_obj_set_width(l, now);
		lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
	}
	G.f_agc_row = f;
}

// The width the visible tags take in font f, a small gap between them
static int32_t agc_row_need(const lv_font_t *f)
{
	int32_t need = 0;

	for (size_t i = 0; i < AGC_N_TAGS; i++) {
		lv_obj_t *l = *C_AGC_TAGS[i].l;
		int32_t w = text_w(f, lv_label_get_text(l)) + 2;

		if (lv_obj_has_flag(l, LV_OBJ_FLAG_HIDDEN))
			continue;
		for (size_t k = 0; k < C_AGC_TAGS[i].n; k++)
			if (text_w(f, C_AGC_TAGS[i].cands[k]) + 2 > w)
				w = text_w(f, C_AGC_TAGS[i].cands[k]) + 2;
		need += w + U(6);
	}
	return need;
}

// After the tags were shown or hidden (update_lines): the largest font that fits; worked
// out again only when the set of visible tags changes
static void agc_row_fit(void)
{
	lv_font_t *const fonts[] = { G.f_med, G.f_small, G.f_tiny };
	lv_font_t *f = G.f_tiny;
	uint32_t mask = 0;

	for (size_t i = 0; i < AGC_N_TAGS; i++)
		if (!lv_obj_has_flag(*C_AGC_TAGS[i].l, LV_OBJ_FLAG_HIDDEN))
			mask |= 1u << i;
	if (mask == G.agc_mask && G.f_agc_row != NULL)
		return;
	G.agc_mask = mask;
	for (size_t i = 0; i < sizeof(fonts) / sizeof(fonts[0]); i++)
		if (agc_row_need(fonts[i]) <= G.w) {
			f = fonts[i];
			break;
		}
	if (f != G.f_agc_row)
		agc_row_font(f);
}

static lv_obj_t *tap_label(lv_obj_t *parent, const lv_font_t *f, uint32_t color, const char *txt,
		lv_event_cb_t cb)
{
	lv_obj_t *l = label(parent, f, color, txt);

	lv_obj_add_flag(l, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_ext_click_area(l, U(8));
	lv_obj_add_event_cb(l, cb, LV_EVENT_CLICKED, NULL);
	return l;
}

static lv_obj_t *button(lv_obj_t *parent, int32_t w, int32_t h, const char *txt, uint32_t bg, lv_obj_t **lbl)
{
	lv_obj_t *b = lv_button_create(parent);
	lv_obj_t *l;

	lv_obj_set_size(b, w, h);
	lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
	lv_obj_set_style_radius(b, U(6), 0);
	lv_obj_set_style_shadow_width(b, 0, 0);
	l = label(b, G.f_med, C_TEXT, txt);
	lv_obj_center(l);
	if (lbl != NULL)
		*lbl = l;
	return b;
}

//
// The selected receiver (2026-12-02): rx[0] is MAIN and rx[1] SUB whichever is selected
// where the core numbers them so (rx_absolute: Command29 rigs, addition 34; the IC-9700,
// addition 35); else rx[0] is the selected one. The app shows and tunes the selected one
// (with SUB selected it showed MAIN, and tuned it), the other is the second
//

static int act_rx(void)
{
	return G.st.rx_absolute && G.st.rx_selected.valid && G.st.rx_selected.value == 1 ? 1 : 0;
}

//
// Split / Duplex (2026-12-02): the rig's byte is 00 off, 01 split, 10 simplex, 11 DUP-,
// 12 DUP+. Split is 01 only: DUP+ on an IC-9700 counted as split, so TX showed the other
// receiver's frequency (and SPLIT switched split off, which it was not). With duplex TX
// is the receiver's frequency minus / plus the offset (core addition 44)
//

static bool split_on(void)
{
	return G.st.split.valid && G.st.split.value == 0x01;
}

// The duplex direction in a Split/Duplex byte: +1 DUP+, -1 DUP-, 0 none
static int dup_dir_of(const struct radio_value *v)
{
	if (!v->valid)
		return 0;
	return v->value == 0x12 ? 1 : v->value == 0x11 ? -1 : 0;
}

// The TX band's duplex (addition 46): the IC-9700 transmits on MAIN with MAIN's duplex
// whichever band is selected; the app showed SUB's shift on SUB (2026-12-03)
static int dup_dir(void)
{
	return dup_dir_of(&G.st.tx_split);
}

// The duplex TX frequency, false without duplex or while the offset is not known
// From the receive frequency kept from before the key-down: while keyed the IC-9700
// reports its TX frequency itself, and the offset added to that showed 433.325 for
// 431.725 (2026-12-02). From rx[0]: MAIN where the core keeps MAIN / SUB apart, the
// receiver otherwise (addition 46)
static bool dup_tx(uint64_t *hz)
{
	static uint64_t G_RX_HZ;	/* the receive frequency while not keyed */
	const struct radio_rx *rx = &G.st.rx[0];
	const bool keyed = (G.st.transmit.valid && G.st.transmit.value != 0) || G.info.ptt;
	const int dir = dup_dir();
	const struct radio_value *off = &G.st.tx_dup_offset;
	uint64_t base;

	if (!keyed)
		G_RX_HZ = rx->freq_valid[0] ? rx->freq_hz[0] : 0;
	base = keyed && G_RX_HZ != 0 ? G_RX_HZ : rx->freq_valid[0] ? rx->freq_hz[0] : 0;
	if (dir == 0 || !off->valid || off->value <= 0 || base == 0)
		return false;
	if (dir < 0 && base <= (uint64_t)off->value)
		return false;
	*hz = dir > 0 ? base + (uint64_t)off->value : base - (uint64_t)off->value;
	return true;
}

//
// Choosers (popups) and their results
//

static void fdv_menu_open(void);
static void c4fm_menu_open(void);

static void on_mode_chosen(int idx, void *ud)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	const struct radio_mode *m = &G.st.rx[act_rx()].mode[0];

	(void)ud;
	if (r != NULL && idx >= 0 && (size_t)idx >= r->n_modes) {	/* after the rig's: FreeDV (2026-12-24), C4FM (2027-01-02) */
		if ((size_t)idx == r->n_modes && fdv_available())
			fdv_menu_open();
		else
			c4fm_menu_open();
		return;
	}
	if (r == NULL || idx < 0 || (size_t)idx >= r->n_modes)
		return;
	G.ops.set_mode(G.ops.ctx, r->modes[idx].num, 0, m->valid ? m->filter : 1);
}

static void on_mode(lv_event_t *e)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	const char *names[UI_CHOOSER_MAX];
	size_t i;
	int cur = -1;

	(void)e;
	if (r == NULL)
		return;
	for (i = 0; i < r->n_modes && i < UI_CHOOSER_MAX; i++) {
		names[i] = r->modes[i].name;
		if (G.st.rx[act_rx()].mode[0].valid && r->modes[i].num == G.st.rx[act_rx()].mode[0].num)
			cur = (int)i;
	}
	if (fdv_available() && i < UI_CHOOSER_MAX)
		names[i++] = "FreeDV";	/* RADE: the rig stays in USB, the app does the modem */
	if (i < UI_CHOOSER_MAX)
		names[i++] = "C4FM";	/* the rig stays in FM, the app decodes */
	ui_chooser_open("Mode", names, i, cur, on_mode_chosen, NULL);
}

static void on_filter(lv_event_t *e)
{
	const struct radio_mode *m = &G.st.rx[act_rx()].mode[0];
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	int next;

	(void)e;
	if (!m->valid || r == NULL || r->n_filters == 0 || strcmp(m->name, "WFM") == 0)	/* WFM: one fixed filter */
		return;
	// Cycle FIL1 -> FIL2 -> FIL3 -> FIL1 as the X6100 FIL key
	next = m->filter + 1;
	if (next > (int)r->n_filters)
		next = 1;
	G.ops.set_mode(G.ops.ctx, m->num, m->data, next);
}

//
// The steps kept across sessions and app restarts (2026-11-22: every connect began at
// 100 Hz). A small text file in the app's own data directory: "step <Hz>" (the last
// one chosen) and "mode <num> <Hz>" per mode; written on each change
//

static char G_STATE_PATH[256];	/* outside G: set before ui_create, which clears G */
static char G_C4_REC_DIR[200];	/* C4FM recordings go here; outside G as well */
static char G_FDV_GRID[9];	/* FreeDV Reporter: the grid square as typed (the reporter keeps its own copy) */

void ui_set_state_path(const char *path)
{
	snprintf(G_STATE_PATH, sizeof(G_STATE_PATH), "%s", path != NULL ? path : "");
}

void ui_set_rec_dir(const char *dir)
{
	snprintf(G_C4_REC_DIR, sizeof(G_C4_REC_DIR), "%s", dir != NULL ? dir : "");
}

//
// FreeDV (and C4FM, 2027-01-02) per rig (2026-12-26): V1 / V2, MAIN / SUB and, with Remember, Receive and TX RADE,
// one set a connection (ui_set_fdv_rig: its server and port); before, one for all, so RADE
// left on for one rig was on for the next. The last used first; the oldest goes
//

#define C_FDV_SETS	16		/* as many as the connect page keeps */

struct fdv_set {
	char rig[80];
	int v1;
	int sub;
	int keep;
	int receive;
	int tx;
	int usbd;		/* USB-D 1.2k (core addition 95) */
	int c4_sub;		/* C4FM (core addition 96): SUB, Remember, Receive */
	int c4_keep;
	int c4_receive;
	int c4_tx;		/* TX C4FM (core addition 98) and how it goes out */
	int c4_level;		/* 0: the default */
	int c4_fm;
	int c4_invert;
	int c4_deemph;
};

static char G_FDV_RIG[80] = "-";	/* outside G: set before ui_create */
static struct fdv_set G_FDV_SETS[C_FDV_SETS];
static size_t G_FDV_SETS_N;

static void state_save(void);

void ui_set_fdv_rig(const char *rig)
{
	size_t n = 0;

	for (; rig != NULL && rig[n] != '\0' && n + 1 < sizeof(G_FDV_RIG); n++)
		G_FDV_RIG[n] = rig[n] > ' ' && rig[n] < 0x7f ? rig[n] : '_';	/* one word in the state file */
	if (n == 0)
		G_FDV_RIG[n++] = '-';
	G_FDV_RIG[n] = '\0';
}

// This rig's set into use; old: the one set for all of before, where no rig has one yet.
// Also run when the screen is made anew with RADE going: then that stays as it is
static void fdv_sets_use(const struct fdv_set *old)
{
	const struct fdv_set *s = G_FDV_SETS_N == 0 ? old : NULL;
	struct fdv_status fs;
	struct c4fm_status cs;

	for (size_t i = 0; i < G_FDV_SETS_N; i++)
		if (strcmp(G_FDV_SETS[i].rig, G_FDV_RIG) == 0)
			s = &G_FDV_SETS[i];
	fdv_rig_set_key(G_FDV_RIG);
	fdv_rig_enable(s != NULL && s->usbd != 0);
	c4fm_tx_settings(&(struct c4fm_tx_set){ .level_db = s != NULL && s->c4_level != 0 ? s->c4_level : C4FM_TX_LEVEL_DEFAULT,
		.fm = s != NULL && s->c4_fm != 0, .invert = s != NULL && s->c4_invert != 0, .deemph = s != NULL && s->c4_deemph != 0 });
	if (s == NULL)
		return;
	G.fdv_v1 = s->v1 != 0;
	G.fdv_rx = s->sub != 0 ? 1 : 0;
	G.fdv_keep = s->keep != 0;
	G.c4fm_rx = s->c4_sub != 0 ? 1 : 0;
	G.c4fm_keep = s->c4_keep != 0;
	c4fm_get(&cs);
	if (G.c4fm_keep && s->c4_receive != 0 && !cs.running)
		(void)c4fm_start(G.c4fm_rx);
	if (G.fdv_keep && fdv_available()) {
		fdv_get(&fs);
		if (s->receive != 0 && !fs.running)
			fdv_start(G.fdv_rx, !G.fdv_v1);
		if (s->tx != 0 && !fs.tx_armed)
			fdv_tx_arm(true);
	}
	if (G.c4fm_keep && s->c4_tx != 0 && !fdv_tx_armed())
		c4fm_tx_arm(true);
	if (s == old)
		state_save();
}

static void fdv_sets_write(FILE *f)
{
	struct fdv_set all[C_FDV_SETS];
	struct fdv_status fs;
	struct c4fm_status cs;
	struct c4fm_tx_set ts;
	size_t n = 1;

	fdv_get(&fs);
	memset(&all[0], 0, sizeof(all[0]));
	snprintf(all[0].rig, sizeof(all[0].rig), "%s", G_FDV_RIG);
	all[0].v1 = G.fdv_v1;
	all[0].sub = G.fdv_rx == 1;
	all[0].keep = G.fdv_keep;
	all[0].usbd = fdv_rig_enabled();
	all[0].receive = G.fdv_keep && fs.running;
	all[0].tx = G.fdv_keep && fs.tx_armed;
	c4fm_get(&cs);
	all[0].c4_sub = G.c4fm_rx == 1;
	all[0].c4_keep = G.c4fm_keep;
	all[0].c4_receive = G.c4fm_keep && cs.running;
	all[0].c4_tx = G.c4fm_keep && c4fm_tx_armed();
	c4fm_tx_get_settings(&ts);
	all[0].c4_level = ts.level_db;
	all[0].c4_fm = ts.fm;
	all[0].c4_invert = ts.invert;
	all[0].c4_deemph = ts.deemph;
	for (size_t i = 0; i < G_FDV_SETS_N && n < C_FDV_SETS; i++)
		if (strcmp(G_FDV_SETS[i].rig, G_FDV_RIG) != 0)
			all[n++] = G_FDV_SETS[i];
	memcpy(G_FDV_SETS, all, n * sizeof(all[0]));
	G_FDV_SETS_N = n;
	for (size_t i = 0; i < n; i++)
		fprintf(f, "fdv_set %s %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n", all[i].rig, all[i].v1, all[i].sub, all[i].keep, all[i].receive,
			all[i].tx, all[i].usbd, all[i].c4_sub, all[i].c4_keep, all[i].c4_receive,
			all[i].c4_tx, all[i].c4_level, all[i].c4_fm, all[i].c4_invert, all[i].c4_deemph);
}

static void state_load(void)
{
	FILE *f;
	char line[512];	/* a D-STAR list: twelve of nine characters; dv_acc twelve of about 32 */
	struct fdv_set old;	/* the one set for all rigs of before 2026-12-26 */
	struct fdv_set r;

	G_FDV_SETS_N = 0;
	memset(&old, 0, sizeof(old));
	if (G_STATE_PATH[0] == '\0' || (f = fopen(G_STATE_PATH, "r")) == NULL)
		return;
	while (fgets(line, sizeof(line), f) != NULL) {
		unsigned int hz;
		int num;

		if (strncmp(line, "dv_acc ", 7) == 0) {	/* access repeaters (addition 79) */
			line[strcspn(line, "\r\n")] = '\0';
			dv_access_parse(&G.dv_access, line + 7);
		} else if (sscanf(line, "step %u", &hz) == 1)
			G.last_step = hz;
		else if (strncmp(line, "dv_pin_rpt ", 11) == 0 || strncmp(line, "dv_pin_ref ", 11) == 0
				|| strncmp(line, "dv_pin_call ", 12) == 0) {	/* pinned (2026-12-14) */
			const enum dv_list l = strncmp(line, "dv_pin_rpt", 10) == 0 ? DV_LIST_RPT
				: strncmp(line, "dv_pin_ref", 10) == 0 ? DV_LIST_REF : DV_LIST_CALL;

			line[strcspn(line, "\r\n")] = '\0';
			dv_book_parse(&G.dv_pins, l, strchr(line, ' ') + 1);
		} else if (strncmp(line, "dv_rpt ", 7) == 0 || strncmp(line, "dv_ref ", 7) == 0 || strncmp(line, "dv_call ", 8) == 0) {
			const enum dv_list l = line[5] == 't' ? DV_LIST_RPT : line[5] == 'f' ? DV_LIST_REF : DV_LIST_CALL;	/* dv_rp(t), dv_re(f), dv_ca(l)l */

			line[strcspn(line, "\r\n")] = '\0';
			dv_book_parse(&G.dv_book, l, strchr(line, ' ') + 1);
		} else if (sscanf(line, "mode %d %u", &num, &hz) == 2 && num >= 0 && num < C_MODE_STEPS)
			G.mode_step[num] = hz;
		else if (strncmp(line, "fdv_call ", 9) == 0) {	/* FreeDV (2026-12-24) */
			line[strcspn(line, "\r\n")] = '\0';
			fdv_set_callsign(line + 9);
		} else if (strncmp(line, "fdv_grid ", 9) == 0) {
			line[strcspn(line, "\r\n")] = '\0';
			fdvr_set_grid(line + 9);
			dv_locator_text(line + 9, G_FDV_GRID, sizeof(G_FDV_GRID));
		} else if (sscanf(line, "fdvr_on %d", &num) == 1)
			fdvr_set_enabled(num != 0);
		else if (strncmp(line, "fdv_set ", 8) == 0) {
			r.usbd = 0;	/* not there before 2026-12-26 */
			r.c4_sub = r.c4_keep = r.c4_receive = 0;	/* nor these before 2027-01-02 */
			r.c4_tx = r.c4_level = r.c4_fm = r.c4_invert = r.c4_deemph = 0;
			if (sscanf(line, "fdv_set %79s %d %d %d %d %d %d %d %d %d %d %d %d %d %d", r.rig, &r.v1, &r.sub, &r.keep, &r.receive, &r.tx,
					&r.usbd, &r.c4_sub, &r.c4_keep, &r.c4_receive, &r.c4_tx, &r.c4_level, &r.c4_fm, &r.c4_invert, &r.c4_deemph) >= 6 && G_FDV_SETS_N < C_FDV_SETS)
				G_FDV_SETS[G_FDV_SETS_N++] = r;
		} else if (sscanf(line, "fdv_v1 %d", &num) == 1)
			old.v1 = num;
		else if (sscanf(line, "fdv_rx %d", &num) == 1)
			old.sub = num == 1;
		else if (sscanf(line, "fdv_keep %d", &num) == 1)
			old.keep = num;
		else if (sscanf(line, "fdv_receive %d", &num) == 1)
			old.receive = num;
		else if (sscanf(line, "fdv_tx %d", &num) == 1)
			old.tx = num;
	}
	fclose(f);

	fdv_sets_use(&old);
}

static void state_save(void)
{
	char tmp[sizeof(G_STATE_PATH) + 8];
	FILE *f;
	int i;

	if (G_STATE_PATH[0] == '\0')
		return;
	snprintf(tmp, sizeof(tmp), "%s.tmp", G_STATE_PATH);
	if ((f = fopen(tmp, "w")) == NULL)
		return;
	fprintf(f, "step %u\n", (unsigned int)G.last_step);
	for (i = 0; i < C_MODE_STEPS; i++)
		if (G.mode_step[i] != 0)
			fprintf(f, "mode %d %u\n", i, (unsigned int)G.mode_step[i]);
	{
		static const char *const C_KEYS[DV_LISTS] = { "dv_rpt", "dv_ref", "dv_call" };
		char t[DV_BOOK_N * (DV_FIELD + 1) + 1];

		for (int l = 0; l < DV_LISTS; l++) {
			dv_book_format(&G.dv_book, (enum dv_list)l, t, sizeof(t));
			if (t[0] != '\0')
				fprintf(f, "%s %s\n", C_KEYS[l], t);
			dv_book_format(&G.dv_pins, (enum dv_list)l, t, sizeof(t));	/* pinned (2026-12-14) */
			if (t[0] != '\0')
				fprintf(f, "dv_pin_%s %s\n", C_KEYS[l] + 3, t);
		}
	}
	{
		char t[DV_ACCESS_N * 40];

		dv_access_format(&G.dv_access, t, sizeof(t));	/* access repeaters (addition 79) */
		if (t[0] != '\0')
			fprintf(f, "dv_acc %s\n", t);
	}
	// FreeDV (2026-12-24): MY CALL, the grid, the reporter, V1 / V2, MAIN / SUB
	if (fdv_callsign()[0] != '\0')
		fprintf(f, "fdv_call %s\n", fdv_callsign());
	if (G_FDV_GRID[0] != '\0')
		fprintf(f, "fdv_grid %s\n", G_FDV_GRID);
	fprintf(f, "fdvr_on %d\n", fdvr_enabled() ? 1 : 0);
	fdv_sets_write(f);
	if (fclose(f) == 0)
		rename(tmp, G_STATE_PATH);
}

//
// FreeDV RADE (core addition 91) and FreeDV Reporter (92), 2026-12-24: a menu from the
// Mode list (its last entry, FreeDV), reopened after each change so it shows the new
// state. Receive on the receiver and version chosen; TX RADE makes PTT send RADE with
// MY CALL; the reporter lists the station on qso.freedv.org while receive runs
//

enum { C_FDV_RX_ON, C_FDV_VER, C_FDV_WHICH, C_FDV_TX, C_FDV_CALL, C_FDV_GRID, C_FDV_REP, C_FDV_KEEP, C_FDV_USBD, C_FDV_N };

static int G_FDV_ACT[C_FDV_N];		/* the menu's lines: what each does */
static char G_FDV_TEXT[C_FDV_N][48];

static void fdv_menu_open(void);
static void set_text_if(lv_obj_t *l, const char *text);

static void fdv_restart(void)
{
	struct fdv_status fs;

	fdv_get(&fs);
	if (fs.running)
		fdv_start(G.fdv_rx, !G.fdv_v1);	/* V1 / V2 or MAIN / SUB changed: receive again with it */
}

static void on_fdv_call(const char *text, void *ud)
{
	(void)ud;
	if (text[0] != '\0')	/* ENT on an empty pad: the call as it was */
		fdv_set_callsign(text);
	state_save();
	fdv_menu_open();
}

static void on_fdv_grid(const char *text, void *ud)
{
	(void)ud;
	if (text[0] == '\0') {	/* ENT on an empty pad: the grid as it was */
		fdv_menu_open();
		return;
	}
	dv_locator_text(text, G_FDV_GRID, sizeof(G_FDV_GRID));	/* the pad has capitals only: JO22ma */
	fdvr_set_grid(G_FDV_GRID);
	state_save();
	fdv_menu_open();
}

static void on_fdv_chosen(int idx, void *ud)
{
	struct fdv_status fs;

	(void)ud;
	if (idx < 0 || idx >= C_FDV_N)
		return;
	fdv_get(&fs);
	switch (G_FDV_ACT[idx]) {
	case C_FDV_RX_ON:
		if (fs.running)
			fdv_stop();
		else {
			fdv_start(G.fdv_rx, !G.fdv_v1);
			fdv_rig_press();
		}
		break;
	case C_FDV_VER:
		G.fdv_v1 = !G.fdv_v1;
		fdv_restart();
		fdv_rig_press();
		break;
	case C_FDV_WHICH:
		G.fdv_rx = G.fdv_rx == 0 ? 1 : 0;
		fdv_restart();
		fdv_rig_press();
		break;
	case C_FDV_TX:
		fdv_tx_arm(!fdv_tx_armed());	/* kept with Remember only: PTT does not send RADE by surprise */
		if (fdv_tx_armed())
			c4fm_tx_arm(false);	/* one of them at a time */
		break;
	case C_FDV_CALL:
		ui_text_open("My call", fdv_callsign()[0] != '\0' ? fdv_callsign() : "PA0ABC", 12, on_fdv_call, NULL);
		return;
	case C_FDV_GRID:
		ui_text_open("Grid (4-8)", G_FDV_GRID[0] != '\0' ? G_FDV_GRID : "JO22", 8, on_fdv_grid, NULL);
		return;
	case C_FDV_REP:
		fdvr_set_enabled(!fdvr_enabled());
		break;
	case C_FDV_KEEP:
		G.fdv_keep = !G.fdv_keep;
		break;
	case C_FDV_USBD:
		fdv_rig_enable(!fdv_rig_enabled());
		fdv_rig_press();
		break;
	default:
		return;
	}
	state_save();
	fdv_menu_open();
}

void ui_fdv_menu_open(void)
{
	fdv_menu_open();
}

static void fdv_menu_open(void)
{
	const char *names[C_FDV_N];
	struct fdv_status fs;
	size_t n = 0;

	fdv_get(&fs);
#define C_FDV_LINE(act, ...) do { \
		snprintf(G_FDV_TEXT[n], sizeof(G_FDV_TEXT[n]), __VA_ARGS__); \
		G_FDV_ACT[n] = (act); \
		names[n] = G_FDV_TEXT[n]; \
		n++; \
	} while (0)
	C_FDV_LINE(C_FDV_RX_ON, "Receive: %s", fs.running ? "ON" : "off");
	C_FDV_LINE(C_FDV_VER, "Version: RADE %s", G.fdv_v1 ? "V1" : "V2");
	if (G.st.receivers >= 2)
		C_FDV_LINE(C_FDV_WHICH, "Receiver: %s", G.fdv_rx == 0 ? "MAIN" : "SUB");
	C_FDV_LINE(C_FDV_TX, "TX RADE: %s", fdv_tx_armed() ? "ON" : "off");	/* on: PTT sends RADE */
	C_FDV_LINE(C_FDV_USBD, "USB-D 1.2k: %s", fdv_rig_enabled() ? "ON" : "off");	/* Receive with V2 sets the rig so (core/fdv_rig.h) */
	C_FDV_LINE(C_FDV_CALL, "My call: %s", fdv_callsign()[0] != '\0' ? fdv_callsign() : "-");
	C_FDV_LINE(C_FDV_GRID, "Grid: %s", G_FDV_GRID[0] != '\0' ? G_FDV_GRID : "-");
	C_FDV_LINE(C_FDV_REP, "Reporter: %s", fdvr_enabled() ? "ON" : "off");	/* qso.freedv.org; the long form did not fit in a monospace font */
	C_FDV_LINE(C_FDV_KEEP, "Remember: %s", G.fdv_keep ? "ON" : "off");	/* Receive and TX RADE for the next start */
#undef C_FDV_LINE
	ui_chooser_open("FreeDV (RADE)", names, n, -1, on_fdv_chosen, NULL);
}

// A tap on the FreeDV lines over the spectrum: the menu
static void on_fdv_lines(lv_event_t *e)
{
	(void)e;
	fdv_menu_open();
}

// The FreeDV lines over the spectrum while receive runs: the modem, the call sign heard,
// the reporter; green in sync, amber when something is to be done, red while transmitting
static void update_fdv(void)
{
	struct fdv_status fs;
	struct fdvr_status rs;
	char l1[96];
	char line[256];
	char warn[48];
	const char *mode = "";
	bool wrong;
	bool rig_warn;	/* USB-D 1.2k: the filter does not fit, or not taken */
	char rig[40];
	char mode_d[16];
	bool busy = false;	/* not in sync and something to do: tune, no audio, silence */
	char what[48];
	char call[24];

	fdv_get(&fs);
	if (G.l_fdv == NULL)
		return;
	if (!fs.running) {
		lv_obj_add_flag(G.l_fdv, LV_OBJ_FLAG_HIDDEN);
		return;
	}
	fdvr_get(&rs);
	// The receiver's mode (2026-12-25): shown after it, a warning in amber in its place when
	// it is wrong for RADE (V2 off USB, anything but USB / LSB)
	if (fs.rx >= 0 && fs.rx < RADIO_MAX_RX && G.st.rx[fs.rx].mode[0].valid) {
		const struct radio_mode *m = &G.st.rx[fs.rx].mode[0];

		snprintf(mode_d, sizeof(mode_d), "%.10s%s", m->name, m->data != 0 ? "-D" : "");
		mode = mode_d;
	}
	wrong = fdv_mode_warning(fs.v2, mode, warn, sizeof(warn));
	rig_warn = fdv_rig_text(rig, sizeof(rig));
	if (fs.tx)
		snprintf(l1, sizeof(l1), "TX RADE %s%s%s%s%s", fs.v2 ? "V2" : "V1", fdv_callsign()[0] != '\0' ? " as " : "",
			fdv_callsign(), wrong ? "  " : "", wrong ? warn : "");
	else if (fs.note_tx[0] != '\0' && fs.tx_armed)
		snprintf(l1, sizeof(l1), "TX RADE: %s", fs.note_tx);
	else if (fs.note[0] != '\0')
		snprintf(l1, sizeof(l1), "RADE: %s", fs.note);
	else if (wrong)
		snprintf(l1, sizeof(l1), "RADE %s %-4s %s", fs.v2 ? "V2" : "V1", fs.rx == 0 ? "MAIN" : "SUB", warn);
	else if (rig_warn)
		snprintf(l1, sizeof(l1), "RADE %s %-4s %s", fs.v2 ? "V2" : "V1", fs.rx == 0 ? "MAIN" : "SUB", rig);
	else if (fs.sync && fs.audio)
		snprintf(l1, sizeof(l1), "RADE %s %-4s %-5s SNR %3.0f dB  %+5.1f Hz", fs.v2 ? "V2" : "V1", fs.rx == 0 ? "MAIN" : "SUB",
			mode, (double)fs.snr_db, (double)fs.foff_hz);
	else {
		// The search at work (2026-12-25): the match, the audio level, the tuning hint
		busy = fdv_search_text(&fs, what, sizeof(what));
		snprintf(l1, sizeof(l1), "RADE %s %-4s %-5s %s", fs.v2 ? "V2" : "V1", fs.rx == 0 ? "MAIN" : "SUB", mode, what);
	}
	// Each part has its own columns (the font is monospace), so nothing moves as another changes
	snprintf(call, sizeof(call), "%s%s", fs.callsign[0] != '\0' ? "DE " : "", fs.callsign);
	snprintf(line, sizeof(line), "%-39s\n%-13s %-16s %-8s", l1, call,
		rs.state == FDVR_OFF ? "" : rs.state == FDVR_ON ? "REPORTER on" :
		rs.state == FDVR_IDLE ? "REPORTER waiting" : "REPORTER failed", fs.tx_armed && !fs.tx ? "TX RADE" : "");
	set_text_if(G.l_fdv, line);
	lv_obj_set_style_text_color(G.l_fdv, lv_color_hex(fs.tx ? C_RED : wrong || busy || rig_warn ? C_AMBER : fs.sync && fs.audio ? C_GREEN : C_DIM), 0);
	lv_obj_remove_flag(G.l_fdv, LV_OBJ_FLAG_HIDDEN);
}

//
// C4FM (core additions 96, 98) in the app, 2027-01-02: a menu from the Mode list (its last
// entry, C4FM), reopened after each change as FreeDV's. Receive on MAIN or SUB: the speech in
// place of the signal, analog FM as always between signals; the stations heard. TX C4FM makes
// PTT send C4FM with MY CALL; its settings and the test signal in a menu of their own
//

enum { C_C4_RX_ON, C_C4_WHICH, C_C4_TX, C_C4_TXSET, C_C4_CALL, C_C4_KEEP, C_C4_HEARD, C_C4_REC, C_C4_N };
enum { C_C4T_TEST, C_C4T_LEVEL, C_C4T_FM, C_C4T_INVERT, C_C4T_DEEMPH, C_C4T_BACK, C_C4T_N };

#define C_C4_REC_S	30

static int G_C4_ACT[C_C4_N];		/* the menu's lines: what each does */
static char G_C4_TEXT[C_C4_N][48];
static char G_C4_HEARD[C4FM_HEARD_MAX + 1][64];

static void c4fm_menu_open(void);
static void c4fm_txset_open(void);

// A line of the heard list: nothing to do but the last, which clears it
static void on_c4fm_heard(int idx, void *ud)
{
	(void)ud;
	if (idx >= 0 && idx == (int)G.c4fm_heard_n)
		c4fm_heard_clear();
	c4fm_menu_open();
}

static void c4fm_heard_open(void)
{
	const char *names[C4FM_HEARD_MAX + 1];
	const int have = c4fm_heard_count();
	size_t n = 0;

	for (int i = 0; i < have && i < C4FM_HEARD_MAX; i++) {
		struct c4fm_heard h;
		struct tm tm;
		char at[8] = "";

		if (!c4fm_heard_get(i, &h))
			break;
		if (gmtime_r(&h.at, &tm) != NULL)
			strftime(at, sizeof(at), "%H:%M", &tm);
		snprintf(G_C4_HEARD[n], sizeof(G_C4_HEARD[n]), "%-5s %-10s %-4s %3us", at, h.call, h.mode,
			(unsigned int)((h.ms + 500u) / 1000u));
		names[n] = G_C4_HEARD[n];
		n++;
	}
	G.c4fm_heard_n = n;
	snprintf(G_C4_HEARD[n], sizeof(G_C4_HEARD[n]), "%s", n > 0 ? "Clear" : "nothing yet");
	names[n] = G_C4_HEARD[n];
	ui_chooser_open("C4FM heard (UTC)", names, n + 1, -1, on_c4fm_heard, NULL);
}

// The call sign is FreeDV's too: one for the station
static void on_c4fm_call(const char *text, void *ud)
{
	(void)ud;
	if (text[0] != '\0')	/* ENT on an empty pad: the call as it was */
		fdv_set_callsign(text);
	state_save();
	c4fm_menu_open();
}

static void c4fm_call_open(void)
{
	ui_text_open("My call", fdv_callsign()[0] != '\0' ? fdv_callsign() : "PA0ABC", 10, on_c4fm_call, NULL);
}

// What the decoder gets, as a WAV (core addition 101): the host sends it on once it is there
static void c4fm_rec_start(void)
{
	char path[240];
	char at[24];
	const time_t now = time(NULL);
	struct tm tm;

	gmtime_r(&now, &tm);
	strftime(at, sizeof(at), "%Y%m%d_%H%M%SZ", &tm);
	snprintf(path, sizeof(path), "%s/c4fm_%s.wav", G_C4_REC_DIR, at);
	(void)c4fm_record(path, C_C4_REC_S);
}

static void on_c4fm_chosen(int idx, void *ud)
{
	struct c4fm_status cs;

	(void)ud;
	if (idx < 0 || idx >= C_C4_N)
		return;
	c4fm_get(&cs);
	switch (G_C4_ACT[idx]) {
	case C_C4_RX_ON:
		if (cs.running)
			c4fm_stop();
		else
			(void)c4fm_start(G.c4fm_rx);
		break;
	case C_C4_WHICH:
		G.c4fm_rx = G.c4fm_rx == 0 ? 1 : 0;
		if (cs.running)
			(void)c4fm_start(G.c4fm_rx);
		break;
	case C_C4_TX:
		if (!c4fm_tx_armed() && fdv_callsign()[0] == '\0') {
			c4fm_call_open();	/* nothing goes out without one */
			return;
		}
		c4fm_tx_arm(!c4fm_tx_armed());
		if (c4fm_tx_armed())
			fdv_tx_arm(false);	/* one of them at a time */
		break;
	case C_C4_TXSET:
		c4fm_txset_open();
		return;
	case C_C4_CALL:
		c4fm_call_open();
		return;
	case C_C4_KEEP:
		G.c4fm_keep = !G.c4fm_keep;
		break;
	case C_C4_HEARD:
		c4fm_heard_open();
		return;
	case C_C4_REC:
		if (!cs.running)
			(void)c4fm_start(G.c4fm_rx);
		c4fm_rec_start();
		return;		/* the menu stays away: the lines over the spectrum count */
	default:
		return;
	}
	state_save();
	c4fm_menu_open();
}

//
// How C4FM goes out (core addition 98), for this rig: TEST TX sends 10 s without speech, for
// setting the level with a second receiver
//

static void on_c4fm_level(int idx, void *ud)
{
	struct c4fm_tx_set s;

	(void)ud;
	c4fm_tx_get_settings(&s);
	s.level_db = C4FM_TX_LEVEL_MAX - idx;
	c4fm_tx_settings(&s);
	state_save();
	c4fm_txset_open();
}

static void c4fm_level_open(void)
{
	static char text[C4FM_TX_LEVEL_MAX - C4FM_TX_LEVEL_MIN + 1][16];
	const char *names[C4FM_TX_LEVEL_MAX - C4FM_TX_LEVEL_MIN + 1];
	struct c4fm_tx_set s;

	c4fm_tx_get_settings(&s);
	for (int i = 0; i <= C4FM_TX_LEVEL_MAX - C4FM_TX_LEVEL_MIN; i++) {
		snprintf(text[i], sizeof(text[i]), "%3d dB", C4FM_TX_LEVEL_MAX - i);
		names[i] = text[i];
	}
	ui_chooser_open("C4FM TX level", names, C4FM_TX_LEVEL_MAX - C4FM_TX_LEVEL_MIN + 1, C4FM_TX_LEVEL_MAX - s.level_db,
		on_c4fm_level, NULL);
}

static void on_c4fm_txset(int idx, void *ud)
{
	struct c4fm_tx_set s;

	(void)ud;
	c4fm_tx_get_settings(&s);
	switch (idx) {
	case C_C4T_TEST:
		if (fdv_callsign()[0] == '\0')
			c4fm_call_open();
		else
			c4fm_tx_test();		/* the menu stays away: the lines over the spectrum tell */
		return;
	case C_C4T_LEVEL:
		c4fm_level_open();
		return;
	case C_C4T_FM:
		s.fm = !s.fm;
		break;
	case C_C4T_INVERT:
		s.invert = !s.invert;
		break;
	case C_C4T_DEEMPH:
		s.deemph = !s.deemph;
		break;
	default:
		c4fm_menu_open();
		return;
	}
	c4fm_tx_settings(&s);
	state_save();
	c4fm_txset_open();
}

static void c4fm_txset_open(void)
{
	static char text[C_C4T_N][32];
	const char *names[C_C4T_N];
	struct c4fm_tx_status tx;
	struct c4fm_tx_set s;

	c4fm_tx_get(&tx);
	c4fm_tx_get_settings(&s);
	snprintf(text[C_C4T_TEST], sizeof(text[0]), "%s", tx.test ? "Stop TEST TX" : "TEST TX (10 s)");
	snprintf(text[C_C4T_LEVEL], sizeof(text[0]), "Level: %d dB", s.level_db);
	snprintf(text[C_C4T_FM], sizeof(text[0]), "Mode: %s", s.fm ? "FM" : "FM-D");
	snprintf(text[C_C4T_INVERT], sizeof(text[0]), "Invert: %s", s.invert ? "ON" : "off");
	snprintf(text[C_C4T_DEEMPH], sizeof(text[0]), "De-emphasis: %s", s.deemph ? "ON" : "off");
	snprintf(text[C_C4T_BACK], sizeof(text[0]), "Back");
	for (int i = 0; i < C_C4T_N; i++)
		names[i] = text[i];
	ui_chooser_open("C4FM transmit", names, C_C4T_N, -1, on_c4fm_txset, NULL);
}

void ui_c4fm_menu_open(void)
{
	c4fm_menu_open();
}

void ui_c4fm_heard_open(void)
{
	c4fm_heard_open();
}

void ui_c4fm_txset_open(void)
{
	c4fm_txset_open();
}

static void c4fm_menu_open(void)
{
	const char *names[C_C4_N];
	struct c4fm_status cs;
	size_t n = 0;

	c4fm_get(&cs);
#define C_C4_LINE(act, ...) do { \
		snprintf(G_C4_TEXT[n], sizeof(G_C4_TEXT[n]), __VA_ARGS__); \
		G_C4_ACT[n] = (act); \
		names[n] = G_C4_TEXT[n]; \
		n++; \
	} while (0)
	C_C4_LINE(C_C4_RX_ON, "Receive: %s", cs.running ? "ON" : "off");
	if (G.st.receivers >= 2)
		C_C4_LINE(C_C4_WHICH, "Receiver: %s", G.c4fm_rx == 0 ? "MAIN" : "SUB");
	if (c4fm_tx_available()) {
		C_C4_LINE(C_C4_TX, "TX C4FM: %s", c4fm_tx_armed() ? "ON" : "off");	/* on: PTT sends C4FM */
		C_C4_LINE(C_C4_TXSET, "TX settings, test");
		C_C4_LINE(C_C4_CALL, "My call: %s", fdv_callsign()[0] != '\0' ? fdv_callsign() : "-");
	}
	C_C4_LINE(C_C4_KEEP, "Remember: %s", G.c4fm_keep ? "ON" : "off");	/* Receive and TX C4FM for the next start with this rig */
	C_C4_LINE(C_C4_HEARD, "Heard: %d", c4fm_heard_count());
	if (G_C4_REC_DIR[0] != '\0')
		C_C4_LINE(C_C4_REC, "Record %d s, to share", C_C4_REC_S);
#undef C_C4_LINE
	ui_chooser_open("C4FM", names, n, -1, on_c4fm_chosen, NULL);
}

// A tap on the C4FM lines over the spectrum: the menu
static void on_c4fm_lines(lv_event_t *e)
{
	(void)e;
	c4fm_menu_open();
}

// The transmit side of the lines: two of 39 columns; false: nothing to say of it, or how the
// last one ended while a station is heard
static bool c4fm_tx_lines(char *out, size_t size, bool heard, bool *bad, bool *on_air)
{
	struct c4fm_tx_status tx;
	struct c4fm_tx_set s;
	char t[160];
	size_t cut;

	c4fm_tx_get(&tx);
	*on_air = tx.on_air;
	*bad = c4fm_tx_text(t, sizeof(t));
	if (tx.on_air) {
		char l1[64];
		char mic[24] = "without speech";

		c4fm_tx_get_settings(&s);
		if (!tx.test)
			snprintf(mic, sizeof(mic), "MIC %3.0f dB", (double)tx.mic_db);
		snprintf(l1, sizeof(l1), "%s %s", tx.test ? "TEST TX" : "TX C4FM", fdv_callsign());
		snprintf(out, size, "%-18s %-4s LEVEL %3d dB  \n%-18s %-8s %-11s", l1, s.fm ? "FM" : "FM-D", s.level_db, mic,
			s.invert ? "INVERTED" : "", s.deemph ? "DE-EMPH" : "");
		return true;
	}
	if (t[0] == '\0' || (!tx.busy && heard))
		return false;
	// Broken at a space, so it stays as wide as the other lines
	cut = strlen(t);
	if (cut > 39) {
		for (cut = 39; cut > 20 && t[cut] != ' '; cut--)
			;
		t[cut] = '\0';
		snprintf(out, size, "%-39s\n%-39.39s", t, t + cut + 1);
	} else {
		snprintf(out, size, "%-39s\n%-39s", t, "");
	}
	return true;
}

// Above what else has the bottom left of the spectrum: RADE's lines, the DV ones
static int32_t c4fm_lines_y(void)
{
	lv_obj_t *const other[] = { G.l_fdv, G.l_dvrx, G.l_dvtx, G.dvc };
	const int32_t h = lv_obj_get_height(G.scope.spec);
	int32_t y = -U(18);

	for (size_t i = 0; i < sizeof(other) / sizeof(other[0]); i++)
		if (other[i] != NULL && !lv_obj_has_flag(other[i], LV_OBJ_FLAG_HIDDEN))
			y = LV_MIN(y, lv_obj_get_y(other[i]) - h - U(2));
	return y;
}

// The C4FM lines over the spectrum while receive runs or TX C4FM is on: the signal, the call
// signs; green with a signal, amber when something is to be done, red while transmitting. Each
// part in its own columns, as FreeDV's
static void update_c4fm(void)
{
	struct c4fm_status cs;
	const struct radio_mode *m = NULL;
	char line[200];
	char l1[64];
	char warn[48];
	char call[24];
	char via[24];
	char meas[48];
	char right[16];
	bool wrong = false;
	bool silent = false;
	bool bad;
	bool on_air;

	if (G.l_c4fm == NULL)
		return;
	c4fm_get(&cs);
	if (c4fm_tx_lines(line, sizeof(line), cs.running && cs.sync, &bad, &on_air)) {
		set_text_if(G.l_c4fm, line);
		lv_obj_set_style_text_color(G.l_c4fm, lv_color_hex(on_air ? C_RED : bad ? C_AMBER : C_DIM), 0);
		lv_obj_set_y(G.l_c4fm, c4fm_lines_y());
		lv_obj_remove_flag(G.l_c4fm, LV_OBJ_FLAG_HIDDEN);
		return;
	}
	// The DV lines have this place: the rig is in DV then, nothing for C4FM to hear
	if ((!cs.running && !c4fm_tx_armed()) || !lv_obj_has_flag(G.l_dvrx, LV_OBJ_FLAG_HIDDEN) ||
			!lv_obj_has_flag(G.l_dvtx, LV_OBJ_FLAG_HIDDEN)) {
		lv_obj_add_flag(G.l_c4fm, LV_OBJ_FLAG_HIDDEN);
		return;
	}
	if (cs.rx >= 0 && cs.rx < RADIO_MAX_RX && G.st.rx[cs.rx].mode[0].valid)
		m = &G.st.rx[cs.rx].mode[0];
	if (cs.running) {
		wrong = c4fm_mode_warning(m != NULL ? m->name : "", warn, sizeof(warn));
		silent = !wrong && !cs.audio;
	}
	if (!cs.running)
		snprintf(l1, sizeof(l1), "C4FM receive off");
	else if (wrong)
		snprintf(l1, sizeof(l1), "C4FM %-4s %s", cs.rx == 0 ? "MAIN" : "SUB", warn);
	else if (silent)
		snprintf(l1, sizeof(l1), "C4FM %-4s no audio from the rig", cs.rx == 0 ? "MAIN" : "SUB");
	else if (cs.sync)
		snprintf(l1, sizeof(l1), "C4FM %-4s %-4s BER %4.1f%% %s", cs.rx == 0 ? "MAIN" : "SUB", cs.mode,
			(double)(cs.ber > 99.0f ? 99.0f : cs.ber), cs.voice && !c4fm_has_voice() ? "no speech" : cs.voip ? "NET" : "");
	else
		snprintf(l1, sizeof(l1), "C4FM %-4s waiting  %3.0f dB%s", cs.rx == 0 ? "MAIN" : "SUB",
			(double)(cs.level_db < -99.0f ? -99.0f : cs.level_db), cs.is_if ? "  IF" : cs.opus ? "  Opus: PCM16" : "");
	snprintf(call, sizeof(call), "%s%s", cs.running && cs.src[0] != '\0' ? "DE " : "", cs.running ? cs.src : "");
	snprintf(via, sizeof(via), "%s%s", cs.running && cs.down[0] != '\0' ? "VIA " : "", cs.running ? cs.down : "");
	if (cs.rec_s > 0)
		snprintf(right, sizeof(right), "REC %3d", cs.rec_s);
	else
		snprintf(right, sizeof(right), "%s", c4fm_tx_armed() ? "TX C4FM" : "");
	snprintf(line, sizeof(line), "%-39s\n%-15s %-15s %-7s", l1, call, via, right);
	// How cleanly it came in (core addition 97), from the rig's 12 kHz IF only; the last over's
	// stays until the next
	if (cs.running && cs.is_if) {
		if (cs.dev_hz > 0.0f)
			snprintf(meas, sizeof(meas), "DEV %4.2f kHz (2.70)  ERR %2.0f%%  %s", (double)(cs.dev_hz > 9990.0f ? 9990.0f : cs.dev_hz) / 1000.0,
				(double)(cs.err_pct > 99.0f ? 99.0f : cs.err_pct), cs.inverted ? "INVERTED" : "");
		else
			snprintf(meas, sizeof(meas), "DEV  --  kHz (2.70)  ERR --%%");
		snprintf(line + strlen(line), sizeof(line) - strlen(line), "\n%-39s", meas);
	}
	set_text_if(G.l_c4fm, line);
	lv_obj_set_style_text_color(G.l_c4fm, lv_color_hex(wrong || silent ? C_AMBER : cs.running && cs.sync ? C_GREEN : C_DIM), 0);
	lv_obj_set_y(G.l_c4fm, c4fm_lines_y());
	lv_obj_remove_flag(G.l_c4fm, LV_OBJ_FLAG_HIDDEN);
}

//
// D-STAR (2026-12-10, core additions 63-65): a long press on the mode in DV lists the
// routes from the local repeater the rig has in R1: local CQ, gateway CQ, echo, info,
// unlink, then the reflectors, repeaters and calls used before (the book, learned from
// what the rig transmits with, its own DR mode too). The route in use is marked
//

static struct {
	enum dv_route kind[UI_CHOOSER_MAX];
	char target[UI_CHOOSER_MAX][DV_FIELD + 1];
	char text[UI_CHOOSER_MAX][32];
	size_t n;
	bool typed[UI_CHOOSER_MAX];	/* New reflector / repeater / call: the letter pad (2026-12-14) */
	bool pinned[UI_CHOOSER_MAX];	/* from G.dv_pins: marked, first in its group */
	int acc[UI_CHOOSER_MAX];	/* an access repeater: its index in G.dv_access, -1 none (addition 79) */
} G_DVC;

static void dvc_add(enum dv_route kind, const char *target)
{
	const size_t i = G_DVC.n;

	if (i >= UI_CHOOSER_MAX)
		return;
	G_DVC.kind[i] = kind;
	G_DVC.typed[i] = false;
	G_DVC.pinned[i] = false;
	G_DVC.acc[i] = -1;
	snprintf(G_DVC.target[i], sizeof(G_DVC.target[i]), "%s", target != NULL ? target : "");
	if (target != NULL)
		snprintf(G_DVC.text[i], sizeof(G_DVC.text[i]), "%s %s",
			kind == DV_LINK ? "Link" : kind == DV_REPEATER ? "Rpt" : "Call", target);
	else
		snprintf(G_DVC.text[i], sizeof(G_DVC.text[i]), "%s", dv_route_name(kind));
	G_DVC.n++;
}

// A reflector, repeater or call typed on the letter pad (2026-12-14): into the book's form
// (core dv_book_entry: REF030C -> REF030 C), the route set, the entry kept in the book. Not
// valid (a reflector or repeater without its module letter): the pad again, with a hint
static const char *dvc_typed_hint(enum dv_route kind, bool again)
{
	if (kind == DV_CALL)
		return "PA3XYZ";
	if (again)
		return kind == DV_LINK ? "module letter last: REF030C" : "module letter last: PI1ALKB";
	return kind == DV_LINK ? "REF030C" : "PI1ALKB";
}

static void on_dv_typed(const char *text, void *ud)
{
	const enum dv_route kind = (enum dv_route)(intptr_t)ud;
	const enum dv_list l = kind == DV_LINK ? DV_LIST_REF : kind == DV_REPEATER ? DV_LIST_RPT : DV_LIST_CALL;
	char e[DV_FIELD + 1];
	struct dv_calls c;

	if (!dv_book_entry(l, text, e)) {
		ui_text_open(kind == DV_LINK ? "New reflector" : kind == DV_REPEATER ? "New repeater" : "New call",
			dvc_typed_hint(kind, true), DV_FIELD, on_dv_typed, ud);
		return;
	}
	if (G.ops.set_dv_tx == NULL || dv_route_make(kind, G.st.dv.r1, e, &c) != 0)
		return;
	if (G.ops.set_dv_tx(G.ops.ctx, c.ur, c.r1, c.r2) == 0 && dv_book_add(&G.dv_book, l, e))
		state_save();
}

// A row of that kind and target in the list already
static bool dvc_has(enum dv_route kind, const char *target)
{
	for (size_t i = 0; i < G_DVC.n; i++)
		if (!G_DVC.typed[i] && G_DVC.kind[i] == kind && strcmp(G_DVC.target[i], target) == 0)
			return true;
	return false;
}

// Pinned (2026-12-14): a long press on a reflector, repeater or call in the route list pins
// it (shown first, marked *, kept in the state file, never pushed out by what is learned);
// on a pinned one it unpins. The list opens again, showing it
static void on_dv_long(int idx, void *ud)
{
	(void)ud;
	if (idx >= 0 && (size_t)idx < G_DVC.n && !G_DVC.typed[idx] && G_DVC.target[idx][0] != '\0') {
		const enum dv_route k = G_DVC.kind[idx];
		const enum dv_list l = k == DV_LINK ? DV_LIST_REF : k == DV_REPEATER ? DV_LIST_RPT : DV_LIST_CALL;
		struct dv_book *p = &G.dv_pins;
		int at = -1;

		for (int i = 0; i < p->n[l]; i++)
			if (strcmp(p->e[l][i], G_DVC.target[idx]) == 0)
				at = i;
		if (at >= 0) {
			memmove(p->e[l][at], p->e[l][at + 1], (size_t)(p->n[l] - at - 1) * sizeof(p->e[l][0]));
			p->n[l]--;
		} else {
			dv_book_add(p, l, G_DVC.target[idx]);
		}
		state_save();
	}
	ui_dv_routes_open();
}

//
// An access repeater picked (addition 79, 2026-12-16): the rig to its VFO first (07: DR
// left, as its own key; out of the rig queue, so the rest waits a moment), then the
// repeater's frequency, DV, its duplex and offset, and R1 / R2 with the route in use kept
// (Gateway CQ stays Gateway CQ, now via the new repeater; Local CQ when there was none).
// Nothing is learned meanwhile: the frequency changes before R1 does
//

#define C_DVA_WAIT_MS	400
#define C_DVA_QUIET_MS	6000

static void dva_pick(const struct dv_access *a)
{
	G.dva_go = *a;
	if (G.ops.send_cmd != NULL)
		(void)G.ops.send_cmd(G.ops.ctx, "VFO Mode");	/* -1 where the rig file has none */
	G.dva_go_at = lv_tick_get() + C_DVA_WAIT_MS;
	if (G.dva_go_at == 0)
		G.dva_go_at = 1;
	G.dva_quiet_until = G.dva_go_at + C_DVA_QUIET_MS;
}

static void dva_step(void)
{
	const struct dv_access *a = &G.dva_go;
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	struct radio_band_stack b;
	char target[DV_FIELD + 1] = "";
	enum dv_route now = DV_NONE;
	struct dv_calls c;

	if (G.dva_go_at == 0 || (int32_t)(lv_tick_get() - G.dva_go_at) < 0)
		return;
	G.dva_go_at = 0;
	(void)G.ops.set_freq(G.ops.ctx, a->freq_hz);
	for (size_t i = 0; r != NULL && i < r->n_modes; i++)
		if (strcmp(r->modes[i].name, "DV") == 0)
			(void)G.ops.set_mode(G.ops.ctx, r->modes[i].num, 0,	/* the VFO may hold another mode */
				G.st.rx[0].mode[0].valid && G.st.rx[0].mode[0].filter > 0 ? G.st.rx[0].mode[0].filter : 1);
	memset(&b, 0, sizeof(b));
	b.valid = true;
	b.dup_valid = true;
	b.duplex = a->duplex;
	b.offset_hz = a->offset_hz;
	if (G.ops.band_stack_apply != NULL)
		(void)G.ops.band_stack_apply(G.ops.ctx, &b);	/* duplex and offset only (no tone) */
	if (G.st.dv.tx_valid)
		now = dv_route_of(G.st.dv.ur, G.st.dv.r2, target);
	if (now == DV_NONE || dv_route_make(now, a->rpt, target[0] != '\0' ? target : NULL, &c) != 0)
		if (dv_route_make(DV_LOCAL, a->rpt, NULL, &c) != 0)
			return;
	(void)G.ops.set_dv_tx(G.ops.ctx, c.ur, c.r1, c.r2);
	G.dva_quiet_until = lv_tick_get() + C_DVA_QUIET_MS;
}

static void on_dv_chosen(int idx, void *ud)
{
	struct dv_calls c;
	const char *target;

	(void)ud;
	if (idx < 0 || (size_t)idx >= G_DVC.n || G.ops.set_dv_tx == NULL)
		return;
	if (G_DVC.acc[idx] >= 0) {	/* an access repeater; the "select MAIN first" row: nothing */
		if (G_DVC.acc[idx] < G.dv_access.n && dv_access_main_selected(&G.st))
			dva_pick(&G.dv_access.e[G_DVC.acc[idx]]);
		return;
	}
	if (G_DVC.typed[idx]) {
		const enum dv_route kind = G_DVC.kind[idx];

		ui_text_open(kind == DV_LINK ? "New reflector" : kind == DV_REPEATER ? "New repeater" : "New call",
			dvc_typed_hint(kind, false), DV_FIELD, on_dv_typed, (void *)(intptr_t)kind);
		return;
	}
	target = G_DVC.target[idx][0] != '\0' ? G_DVC.target[idx] : NULL;
	if (dv_route_make(G_DVC.kind[idx], G.st.dv.r1, target, &c) != 0)
		return;
	if (G.ops.set_dv_tx(G.ops.ctx, c.ur, c.r1, c.r2) == 0 && target != NULL) {
		const enum dv_list l = G_DVC.kind[idx] == DV_LINK ? DV_LIST_REF :
			G_DVC.kind[idx] == DV_REPEATER ? DV_LIST_RPT : DV_LIST_CALL;

		if (dv_book_add(&G.dv_book, l, target))
			state_save();
	}
}

void ui_dv_routes_open(void)
{
	static const enum dv_route C_FIXED[] = { DV_LOCAL, DV_GATEWAY, DV_ECHO, DV_INFO, DV_UNLINK };
	const struct radio_mode *m = &G.st.rx[act_rx()].mode[0];
	const char *names[UI_CHOOSER_MAX];
	char gw[DV_FIELD + 1];
	char now_target[DV_FIELD + 1];
	char title[64];
	enum dv_route now;
	int sel = -1;

	bool have_rpt;

	if (!m->valid || strcmp(m->name, "DV") != 0 || G.ops.set_dv_tx == NULL || !G.st.dv.tx_valid)
		return;
	// No repeater in R1: the routes start from one; only the learned access repeaters then
	have_rpt = dv_gateway_of(G.st.dv.r1, gw);
	if (!have_rpt && G.dv_access.n == 0)
		return;
	now = dv_route_of(G.st.dv.ur, G.st.dv.r2, now_target);
	G_DVC.n = 0;

	// Reply to the last caller first (2026-12-14, as x6100_trx): UR his call, through the
	// gateway; only a caller heard while connected (one from before is not shown either)
	if (have_rpt && G.st.dv.rx_valid && G.st.dv.rx_seq != 0 && G.st.dv.rx_seen && G.st.dv.rx_call[0] != ' ') {
		char rc[DV_FIELD + 1];
		size_t k;

		dv_field(rc, G.st.dv.rx_call);
		dvc_add(DV_CALL, rc);
		snprintf(G_DVC.text[G_DVC.n - 1], sizeof(G_DVC.text[0]), "Reply %s", rc);
		for (k = strlen(G_DVC.text[G_DVC.n - 1]); k > 0 && G_DVC.text[G_DVC.n - 1][k - 1] == ' '; k--)
			G_DVC.text[G_DVC.n - 1][k - 1] = '\0';
	}
	for (size_t i = 0; have_rpt && i < sizeof(C_FIXED) / sizeof(C_FIXED[0]); i++)
		dvc_add(C_FIXED[i], NULL);
	// Access repeaters (addition 79): another one to key into, with its frequency and
	// shift ("Use PI1ALK C  145.7375 -0.6"); not the one in R1 now
	if (G.dv_access.n > 0 && !dv_access_main_selected(&G.st)) {	/* a pick would go to SUB */
		dvc_add(DV_NONE, NULL);
		snprintf(G_DVC.text[G_DVC.n - 1], sizeof(G_DVC.text[0]), "Repeaters: select MAIN first");
		G_DVC.acc[G_DVC.n - 1] = G.dv_access.n;	/* out of range: nothing happens */
	}
	for (int i = 0; i < G.dv_access.n && G_DVC.n < UI_CHOOSER_MAX && dv_access_main_selected(&G.st); i++) {
		char t[48];

		if (strcmp(G.dv_access.e[i].rpt, G.st.dv.r1) == 0)
			continue;
		dvc_add(DV_NONE, NULL);
		dv_access_text(&G.dv_access.e[i], t, sizeof(t));
		snprintf(G_DVC.text[G_DVC.n - 1], sizeof(G_DVC.text[0]), "Use %.27s", t);
		G_DVC.acc[G_DVC.n - 1] = i;
	}
	// The books, by kind: the pinned ones first (marked *, 2026-12-14), then the learned
	// ones; each once (not the reply's call again), not the local repeater as a route
	if (have_rpt) {
		static const struct { enum dv_list l; enum dv_route k; } C_LISTS[] = {
			{ DV_LIST_REF, DV_LINK }, { DV_LIST_RPT, DV_REPEATER }, { DV_LIST_CALL, DV_CALL },
		};

		for (size_t j = 0; j < sizeof(C_LISTS) / sizeof(C_LISTS[0]); j++) {
			for (int pass = 0; pass < 2; pass++) {
				const struct dv_book *b = pass == 0 ? &G.dv_pins : &G.dv_book;

				for (int i = 0; i < b->n[C_LISTS[j].l]; i++) {
					const char *e = b->e[C_LISTS[j].l][i];

					if ((C_LISTS[j].k == DV_REPEATER && strcmp(e, G.st.dv.r1) == 0) || dvc_has(C_LISTS[j].k, e))
						continue;
					dvc_add(C_LISTS[j].k, e);
					if (pass == 0 && G_DVC.n > 0) {
						char t[sizeof(G_DVC.text[0])];

						G_DVC.pinned[G_DVC.n - 1] = true;
						snprintf(t, sizeof(t), "* %s", G_DVC.text[G_DVC.n - 1]);
						snprintf(G_DVC.text[G_DVC.n - 1], sizeof(G_DVC.text[0]), "%s", t);
					}
				}
			}
		}
	}

	// Typed on the letter pad (2026-12-14): one not in the lists yet
	{
		static const struct { enum dv_route kind; const char *text; } C_NEW[] = {
			{ DV_LINK, "New reflector..." }, { DV_REPEATER, "New repeater..." }, { DV_CALL, "New call..." },
		};

		for (size_t i = 0; have_rpt && i < sizeof(C_NEW) / sizeof(C_NEW[0]) && G_DVC.n < UI_CHOOSER_MAX; i++) {
			dvc_add(C_NEW[i].kind, NULL);
			snprintf(G_DVC.text[G_DVC.n - 1], sizeof(G_DVC.text[0]), "%s", C_NEW[i].text);
			G_DVC.typed[G_DVC.n - 1] = true;
		}
	}
	for (size_t i = 0; i < G_DVC.n; i++) {
		names[i] = G_DVC.text[i];
		if (sel < 0 && !G_DVC.typed[i] && G_DVC.acc[i] < 0 && G_DVC.kind[i] == now
				&& (G_DVC.target[i][0] == '\0' || strcmp(G_DVC.target[i], now_target) == 0))
			sel = (int)i;
	}
	if (have_rpt)
		snprintf(title, sizeof(title), "D-STAR via %s", G.st.dv.r1);
	else
		snprintf(title, sizeof(title), "D-STAR: no repeater in R1");
	ui_chooser_open_long(title, names, G_DVC.n, sel, on_dv_chosen, on_dv_long, NULL);	/* long: pin / unpin */
}

static void on_mode_long(lv_event_t *e)
{
	(void)e;
	ui_dv_routes_open();
}

// The book learns what the rig transmits with (each refresh; saved when it changed)
static void dv_learn_routes(void);

static void dv_learn(void)
{
	struct dv_access a;

	// Addition 79: the access repeater the rig sits on, with its frequency and shift
	if ((G.dva_quiet_until == 0 || (int32_t)(lv_tick_get() - G.dva_quiet_until) >= 0) && dv_access_from(&G.st, &a)
			&& dv_access_add(&G.dv_access, &a))
		state_save();
	dv_learn_routes();
}

static void dv_learn_routes(void)
{
	if (!G.st.dv.tx_valid || (strcmp(G.dv_learned[0], G.st.dv.ur) == 0 &&
			strcmp(G.dv_learned[1], G.st.dv.r1) == 0 && strcmp(G.dv_learned[2], G.st.dv.r2) == 0))
		return;
	snprintf(G.dv_learned[0], sizeof(G.dv_learned[0]), "%s", G.st.dv.ur);
	snprintf(G.dv_learned[1], sizeof(G.dv_learned[1]), "%s", G.st.dv.r1);
	snprintf(G.dv_learned[2], sizeof(G.dv_learned[2]), "%s", G.st.dv.r2);
	if (dv_book_learn(&G.dv_book, G.st.dv.ur, G.st.dv.r1, G.st.dv.r2))
		state_save();
}

static void set_text_if(lv_obj_t *l, const char *text);

// Trailing spaces off a D-STAR field, into out
static void dv_trim(char *out, size_t size, const char *in)
{
	size_t n = strlen(in);

	while (n > 0 && in[n - 1] == ' ')
		n--;
	snprintf(out, size, "%.*s", (int)n, in);
}

// What is received in DV (core addition 69), over the bottom left of the spectrum while a
// receiver is in DV: the caller /note > UR, then RPT1 and the message; green while the
// rig receives a voice call or a signal (status bits 6, 4), the age after a pause
static void update_dvrx(void)
{
	const struct radio_mode *m = &G.st.rx[act_rx()].mode[0];
	char call[9];
	char note[5];
	char ur[9];
	char r1[9];
	char msg[21];
	char loc[40];
	char line[160];
	const bool busy = G.st.dv.rx_status.valid &&
		(G.st.dv.rx_status.value & (RADIO_DV_RX_VOICE | RADIO_DV_RX_SIGNAL)) != 0;

	// The route the rig transmits with (addition 75, 2026-12-14), in DV, caller or not
	{
		const bool dv = m->valid && strcmp(m->name, "DV") == 0;
		char tx[64];
		char shown[72];
		enum dv_route k = DV_NONE;

		if (dv && G.st.dv.tx_valid)
			k = dv_route_text(G.st.dv.ur, G.st.dv.r1, G.st.dv.r2, tx, sizeof(tx));
		if (k == DV_NONE) {
			lv_obj_add_flag(G.l_dvtx, LV_OBJ_FLAG_HIDDEN);
		} else {
			snprintf(shown, sizeof(shown), "TX %s", tx);
			set_text_if(G.l_dvtx, shown);
			lv_obj_set_style_text_color(G.l_dvtx, lv_color_hex(dv_route_is_command(k) ? C_AMBER : C_ACCENT), 0);
			lv_obj_remove_flag(G.l_dvtx, LV_OBJ_FLAG_HIDDEN);
		}
	}

	// A caller heard only before the connect is not shown (2026-12-13): the rig keeps its
	// last caller, from when is not known
	if (!m->valid || strcmp(m->name, "DV") != 0 || !G.st.dv.rx_valid || G.st.dv.rx_seq == 0 || !G.st.dv.rx_seen) {
		lv_obj_add_flag(G.l_dvrx, LV_OBJ_FLAG_HIDDEN);
		return;
	}
	if (G.dvrx_seq != G.st.dv.rx_seq || busy) {
		G.dvrx_seq = G.st.dv.rx_seq;
		G.dvrx_from = lv_tick_get();
	}
	dv_trim(call, sizeof(call), G.st.dv.rx_call);
	dv_trim(note, sizeof(note), G.st.dv.rx_note);
	dv_trim(ur, sizeof(ur), G.st.dv.rx_ur);
	dv_trim(r1, sizeof(r1), G.st.dv.rx_r1);
	dv_trim(msg, sizeof(msg), G.st.dv.rx_msg_valid ? G.st.dv.rx_msg : "");
	// Addition 70: the caller's locator when its D-PRS position is its own (PA3XYZ or PA3XYZ-7)
	loc[0] = '\0';
	if (G.st.dv.gps_valid && call[0] != '\0' && strncmp(G.st.dv.gps_call, call, strlen(call)) == 0 &&
			(G.st.dv.gps_call[strlen(call)] == '\0' || G.st.dv.gps_call[strlen(call)] == '-')) {
		double km = 0.0;
		int brg = 0;

		if (G.st.dv.my_pos_valid) {	/* addition 71: the distance and bearing from the rig */
			dv_distance(G.st.dv.my_lat, G.st.dv.my_lon, G.st.dv.gps_lat, G.st.dv.gps_lon, &km, &brg);
			snprintf(loc, sizeof(loc), "  %s %.0f km %03d\xc2\xb0", G.st.dv.gps_locator, km, brg);
		} else {
			snprintf(loc, sizeof(loc), "  %s", G.st.dv.gps_locator);
		}
	}
	if (busy) {
		snprintf(line, sizeof(line), "%s%s%s > %s\n%s%s  %s", call, note[0] != '\0' ? " /" : "", note, ur, r1, loc, msg);
	} else {
		const uint32_t s = (lv_tick_get() - G.dvrx_from) / 1000u;

		snprintf(line, sizeof(line), "%s%s%s > %s  %um%02us ago\n%s%s  %s", call, note[0] != '\0' ? " /" : "", note,
			ur, (unsigned int)(s / 60u), (unsigned int)(s % 60u), r1, loc, msg);
	}
	set_text_if(G.l_dvrx, line);
	lv_obj_set_style_text_color(G.l_dvrx, lv_color_hex(busy ? C_GREEN : C_DIM), 0);
	lv_obj_remove_flag(G.l_dvrx, LV_OBJ_FLAG_HIDDEN);
}


//
// The D-STAR caller card (core addition 78, 2026-12-16): the core's fields and timing
// (dv_card_make / dv_card_due), as x6100_trx's and wfba2's; in DV only
//

static void on_dv_card(lv_event_t *e)
{
	(void)e;
	dv_card_close(&G.dvc_timer);
	lv_obj_add_flag(G.dvc, LV_OBJ_FLAG_HIDDEN);
}

static void update_dvcard(void)
{
	const struct radio_mode *m = &G.st.rx[act_rx()].mode[0];
	const bool dv = m->valid && strcmp(m->name, "DV") == 0;
	const bool due = dv_card_due(&G.dvc_timer, &G.st, (int64_t)lv_tick_get(), DV_CARD_HOLD_S);
	dv_card_t c;
	char body[160];
	char rpt[40];
	int k = 0;

	if (!dv || !due || !dv_card_make(&G.st, &c)) {
		lv_obj_add_flag(G.dvc, LV_OBJ_FLAG_HIDDEN);
		return;
	}
	set_text_if(G.dvc_call, c.call);
	lv_obj_set_style_text_color(G.dvc_call, lv_color_hex(c.receiving ? C_GREEN : C_TEXT), 0);
	set_text_if(G.dvc_st, c.receiving ? "RX" : "heard");
	lv_obj_set_style_text_color(G.dvc_st, lv_color_hex(c.receiving ? C_GREEN : C_DIM), 0);

	body[0] = '\0';
	if (c.msg[0] != '\0')
		k += snprintf(body + k, sizeof(body) - (size_t)k, "%s", c.msg);
	if (c.pos_valid && k >= 0 && (size_t)k < sizeof(body))
		k += snprintf(body + k, sizeof(body) - (size_t)k, "%s%s  %s", k > 0 ? "\n" : "", c.lat, c.lon);
	if (c.dist_valid && k >= 0 && (size_t)k < sizeof(body))
		k += snprintf(body + k, sizeof(body) - (size_t)k, "%s%.0f km  %03d\xc2\xb0  %s", k > 0 ? "\n" : "", c.km, c.bearing,
			c.locator);
	else if (c.pos_valid && k >= 0 && (size_t)k < sizeof(body))
		snprintf(body + k, sizeof(body) - (size_t)k, "%s%s", k > 0 ? "\n" : "", c.locator);
	set_text_if(G.dvc_body, body);
	lv_obj_update_flag(G.dvc_body, LV_OBJ_FLAG_HIDDEN, body[0] == '\0');

	if (c.tx_kind != DV_NONE) {
		char tx[72];

		snprintf(tx, sizeof(tx), "TX %s", c.tx);
		set_text_if(G.dvc_tx, tx);
		lv_obj_set_style_text_color(G.dvc_tx, lv_color_hex(dv_route_is_command(c.tx_kind) ? C_AMBER : C_ACCENT), 0);
	}
	lv_obj_update_flag(G.dvc_tx, LV_OBJ_FLAG_HIDDEN, c.tx_kind == DV_NONE);
	snprintf(rpt, sizeof(rpt), "R1 %s  to %s", c.r1, c.ur);
	set_text_if(G.dvc_rpt, rpt);
	lv_obj_remove_flag(G.dvc, LV_OBJ_FLAG_HIDDEN);
	lv_obj_add_flag(G.l_dvrx, LV_OBJ_FLAG_HIDDEN);	/* the card carries them */
	lv_obj_add_flag(G.l_dvtx, LV_OBJ_FLAG_HIDDEN);
}

//
// D-STAR details (2026-12-14): a tap on the TX row or the received lines. Everything the
// rig has that the two lines leave out: the caller with UR / R1 / R2 and its message, its
// GPS position with altitude, course and speed, the GPS time and message; what the rig
// transmits with (MY call, UR / R1 / R2, TX message)
//

// A field for the text: no trailing spaces, "-" when empty
static const char *dvd_field(const char *in, char *buf, size_t size)
{
	size_t n;

	snprintf(buf, size, "%s", in);
	for (n = strlen(buf); n > 0 && buf[n - 1] == ' '; n--)
		buf[n - 1] = '\0';
	if (buf[0] == '\0')
		snprintf(buf, size, "-");
	return buf;
}

static void on_dv_details(lv_event_t *e)
{
	(void)e;
	ui_dv_details_open();
}

void ui_dv_details_open(void)
{
	char t[1024];
	char a[DV_FIELD + 2], b[DV_FIELD + 2], c[DV_FIELD + 2], d[DV_FIELD + 2];
	int k = 0;

	if (G.st.dv.rx_valid && G.st.dv.rx_seq != 0 && G.st.dv.rx_seen) {
		k += snprintf(t + k, sizeof(t) - (size_t)k, "Heard  %s%s%s\nTo  %s\nR1  %s    R2  %s\n",
			dvd_field(G.st.dv.rx_call, a, sizeof(a)), G.st.dv.rx_note[0] != ' ' && G.st.dv.rx_note[0] != '\0' ? " /" : "",
			G.st.dv.rx_note, dvd_field(G.st.dv.rx_ur, b, sizeof(b)), dvd_field(G.st.dv.rx_r1, c, sizeof(c)),
			dvd_field(G.st.dv.rx_r2, d, sizeof(d)));
		if (G.st.dv.rx_msg_valid && G.st.dv.rx_msg[0] != '\0')
			k += snprintf(t + k, sizeof(t) - (size_t)k, "Message  %s\n", G.st.dv.rx_msg);
		if (G.st.dv.gps_valid) {
			char lat[24], lon[24];

			dv_coord(G.st.dv.gps_lat, true, lat, sizeof(lat));
			dv_coord(G.st.dv.gps_lon, false, lon, sizeof(lon));
			k += snprintf(t + k, sizeof(t) - (size_t)k, "\nGPS  %s  %s\n%s  %s\n", G.st.dv.gps_call, G.st.dv.gps_locator,
				lat, lon);
			if (G.st.dv.my_pos_valid) {
				double km = 0.0;
				int brg = 0;

				dv_distance(G.st.dv.my_lat, G.st.dv.my_lon, G.st.dv.gps_lat, G.st.dv.gps_lon, &km, &brg);
				k += snprintf(t + k, sizeof(t) - (size_t)k, "%.1f km  %03d\xc2\xb0 from here\n", km, brg);
			}
			if (G.st.dv.gps_alt_valid)
				k += snprintf(t + k, sizeof(t) - (size_t)k, "Altitude  %.0f m\n", G.st.dv.gps_alt_m);
			if (G.st.dv.gps_course >= 0 && G.st.dv.gps_speed_tenths > 0)	/* standing still: none */
				k += snprintf(t + k, sizeof(t) - (size_t)k, "Moving  %03d\xc2\xb0  %d.%d km/h\n", G.st.dv.gps_course,
					G.st.dv.gps_speed_tenths / 10, G.st.dv.gps_speed_tenths % 10);
			if (G.st.dv.gps_time[0] != '\0')
				k += snprintf(t + k, sizeof(t) - (size_t)k, "Time  %s UTC\n", G.st.dv.gps_time);
		}
		if (G.st.dv.gps_msg_valid && G.st.dv.gps_msg[0] != '\0')
			k += snprintf(t + k, sizeof(t) - (size_t)k, "GPS message  %s: %s\n", G.st.dv.gps_msg_call, G.st.dv.gps_msg);
	} else {
		k += snprintf(t + k, sizeof(t) - (size_t)k, "Nothing heard since the connect\n");
	}
	if (G.st.dv.my_valid || G.st.dv.tx_valid || G.st.dv.msg_valid)
		k += snprintf(t + k, sizeof(t) - (size_t)k, "\n");
	if (G.st.dv.my_valid && k >= 0 && (size_t)k < sizeof(t))
		k += snprintf(t + k, sizeof(t) - (size_t)k, "My call  %s%s%s\n", dvd_field(G.st.dv.my, a, sizeof(a)),
			G.st.dv.my_note[0] != ' ' && G.st.dv.my_note[0] != '\0' ? " /" : "", G.st.dv.my_note);
	if (G.st.dv.tx_valid && k >= 0 && (size_t)k < sizeof(t))
		k += snprintf(t + k, sizeof(t) - (size_t)k, "TX  UR %s  R1 %s  R2 %s\n", dvd_field(G.st.dv.ur, b, sizeof(b)),
			dvd_field(G.st.dv.r1, c, sizeof(c)), dvd_field(G.st.dv.r2, d, sizeof(d)));
	if (G.st.dv.msg_valid && G.st.dv.msg[0] != '\0' && k >= 0 && (size_t)k < sizeof(t))
		snprintf(t + k, sizeof(t) - (size_t)k, "TX message  %s\n", G.st.dv.msg);
	ui_info_open("D-STAR", t);
}

static void on_step_chosen(int idx, void *ud)
{
	const struct radio_mode *m = &G.st.rx[act_rx()].mode[0];

	(void)ud;
	if (idx >= 0 && (size_t)idx < C_N_STEPS) {
		G.ops.set_step(G.ops.ctx, C_STEPS[idx]);
		// Kept for this mode (2026-11-18): back when the mode comes back; and as the last
		// one chosen, for a mode without its own; both on disk (2026-11-22)
		if (m->valid && m->num >= 0 && m->num < C_MODE_STEPS)
			G.mode_step[m->num] = C_STEPS[idx];
		G.last_step = C_STEPS[idx];
		state_save();
	}
}

// A mode change (here or on the rig), or a new session (last_mode -1: it began at 100 Hz):
// the step kept for that mode, else the last one chosen
static void mode_step_follow(void)
{
	const struct radio_mode *m = &G.st.rx[act_rx()].mode[0];
	uint32_t step;

	if (!m->valid || m->num == G.last_mode)
		return;
	G.last_mode = m->num;
	step = m->num >= 0 && m->num < C_MODE_STEPS && G.mode_step[m->num] != 0 ? G.mode_step[m->num] : G.last_step;
	if (step != 0)
		G.ops.set_step(G.ops.ctx, step);
}

//
// Filter width (2026-11-18): a long press on FIL1 / 2 / 3, the width of that filter in
// the current mode (Filter Width, the rig's 1A 03). The widths the rig takes, at most
// UI_CHOOSER_MAX: 50-500 Hz by 50, 600-3600 by 200; AM 200-10000 by 400. Not in FM
//

static uint32_t G_FW[UI_CHOOSER_MAX];
static size_t G_FW_N;

static void on_width_chosen(int idx, void *ud)
{
	(void)ud;
	if (idx >= 0 && (size_t)idx < G_FW_N)
		G.ops.set_value(G.ops.ctx, "Filter Width", (int)G_FW[idx]);
}

static void on_filter_long(lv_event_t *e)
{
	static char texts[UI_CHOOSER_MAX][16];
	const char *names[UI_CHOOSER_MAX];
	const struct radio_mode *m = &G.st.rx[act_rx()].mode[0];
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	const bool am = m->valid && strcmp(m->name, "AM") == 0;
	char title[128];
	int sel = -1;
	uint32_t w;
	size_t i;

	(void)e;
	if (!m->valid || r == NULL || rigfile_cmd(r, "Filter Width") == NULL || strstr(m->name, "FM") != NULL)
		return;

	G_FW_N = 0;
	if (am) {
		for (w = 200; w <= 10000 && G_FW_N < UI_CHOOSER_MAX; w += 400)
			G_FW[G_FW_N++] = w;
	} else {
		for (w = 50; w <= 500; w += 50)
			G_FW[G_FW_N++] = w;
		for (w = 600; w <= 3600 && G_FW_N < UI_CHOOSER_MAX; w += 200)
			G_FW[G_FW_N++] = w;
	}
	for (i = 0; i < G_FW_N; i++) {
		snprintf(texts[i], sizeof(texts[i]), "%u Hz", (unsigned int)G_FW[i]);
		names[i] = texts[i];
		if (fw_shown()->valid && (int)G_FW[i] == fw_shown()->value)
			sel = (int)i;
	}
	snprintf(title, sizeof(title), "%s width (%s)", m->filter_name[0] != '\0' ? m->filter_name : "Filter", m->name);
	ui_chooser_open(title, names, G_FW_N, sel, on_width_chosen, NULL);
}

//
// Squelch (2026-11-18): SQL in the AGC row, a tap: the slider (Squelch, 0-255)
//

static void on_sql_changed(int value, void *ud)
{
	(void)ud;
	G.ops.set_value(G.ops.ctx, "Squelch", value);
}

static void on_sql(lv_event_t *e)
{
	(void)e;
	ui_slider_open("Squelch", 0, 255, SQL_SHOWN()->valid ? SQL_SHOWN()->value : 0, on_sql_changed, NULL);
}


//
// RF power (2026-11-20: turned down on the rig, 0 % on the IC-7851, and not seen from
// here): PWR and its level in % beside the meter, a tap the slider (RF Power, 0-255)
//

static void on_pwr_changed(int value, void *ud)
{
	(void)ud;
	G.ops.set_value(G.ops.ctx, "RF Power", value);
}

static double pwr_w(int level);	/* below, with the band's power */

// The slider's value (2026-12-21): "35%  69 W" as the PWR label, % alone where the band's
// power is not known
static void pwr_text(int value, char *out, size_t size)
{
	const int pct = (value * 100 + 127) / 255;
	const double w = pwr_w(value);

	if (w >= 9.95)
		snprintf(out, size, "%d%%  %.0f W", pct, w);
	else if (w >= 0.0)
		snprintf(out, size, "%d%%  %.1f W", pct, w);
	else
		snprintf(out, size, "%d%%", pct);
}

static void on_pwr(lv_event_t *e)
{
	(void)e;
	ui_slider_open_fmt("RF power", 0, 255, G.st.rf_power.valid ? G.st.rf_power.value : 0, on_pwr_changed, NULL,
		pwr_text);
}
//
// Bands (2026-11-18): the band button in the mode row, the rig file's bands (one per
// name); each band keeps the last frequency used in it, else its start
//

static int G_BAND_IDX[UI_CHOOSER_MAX];	/* the chooser line -> the rig file's band */
static size_t G_BAND_N;

static int band_of(uint64_t hz)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	size_t i;

	if (r == NULL)
		return -1;
	for (i = 0; i < r->n_bands && i < RIG_MAX_BANDS; i++)
		if (hz >= r->bands[i].start && hz <= r->bands[i].end)
			return (int)i;
	return -1;
}

static void select_other_rx(void);
static bool rig_has_ms(void);

// Core addition 45 (2026-12-03): a band in the group the other receiver is on, on a band
// group rig with both receivers in use (IC-9700: MAIN and SUB never on one band; the rig
// refuses a receiver there, FA)
static bool band_of_other(const struct rig_def *r, int b)
{
	const struct radio_rx *o = &G.st.rx[1 - act_rx()];

	return b >= 0 && r->bands[b].group != 0 && rig_has_ms() && !G.st.sub_off && o->freq_valid[0] &&
		rigfile_band_group(r, o->freq_hz[0]) == r->bands[b].group;
}

// Within the band on a band group rig (addition 45): a target outside the band the
// receiver is on comes round from its other edge, as the rig's tuning (144 - 148 - 144)
static uint64_t band_wrap(uint64_t cur, uint64_t target)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	uint64_t lo = 0;
	uint64_t hi = 0;
	int64_t off;

	if (r == NULL || !rigfile_band_span(r, cur, &lo, &hi) || hi <= lo || (target >= lo && target <= hi))
		return target;
	off = ((int64_t)target - (int64_t)lo) % (int64_t)(hi - lo);
	if (off < 0)
		off += (int64_t)(hi - lo);
	return lo + (uint64_t)off;
}

// To a band: the frequency, then the mode where known (the rig's mode stayed: 80 m in
// LSB, every band after it LSB, an IC-705, 2026-12-03)
static void band_go(int b, uint64_t hz, const struct radio_mode *m)
{
	if (G.ops.set_freq(G.ops.ctx, hz) != 0)
		return;
	G.went_band = b;
	G.went_hz = hz;
	if (m == NULL || !m->valid || m->num < 0)
		return;
	G.ops.set_mode(G.ops.ctx, m->num, m->data, m->filter >= 1 ? m->filter : 1);
}

// The rig file band (of that name) where this session kept a frequency for it, -1 none:
// the band chooser lists one entry a name, the frequency was kept under the entry it was in
static int kept_band(const struct rig_def *r, int b)
{
	if (G.band_hz[b] != 0)
		return b;
	for (size_t i = 0; i < r->n_bands && i < RIG_MAX_BANDS; i++)
		if (G.band_hz[i] != 0 && strcmp(r->bands[i].name, r->bands[b].name) == 0)
			return (int)i;
	return -1;
}

// Without a band stacking register answer: where the receiver last was on the band in
// this session and its mode there, else the band's start in the rig's mode
static void band_go_kept(const struct rig_def *r, int b)
{
	const int k = kept_band(r, b);

	if (k >= 0)
		band_go(k, G.band_hz[k], &G.band_mode[k]);
	else
		band_go(b, r->bands[b].start, NULL);
}

// The band stacking register answer for the band chosen (frequency and mode as the
// rig's own band key recalls them, as wfba2), or after 1 s without one, what was kept
static void band_wait_check(void)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	struct radio_band_stack bs;
	uint32_t seq = 0;

	if (!G.bw_active)
		return;
	if (r == NULL || G.ops.get_band_stack == NULL) {
		G.bw_active = false;
		return;
	}
	if (G.ops.get_band_stack(G.ops.ctx, &bs, &seq) && seq != G.bw_seq && bs.bsr == G.bw_bsr) {
		const struct radio_mode m = { .valid = bs.mode_num >= 0, .num = bs.mode_num, .data = bs.data,
			.filter = bs.filter };

		G.bw_active = false;
		band_go(G.bw_band, bs.freq_hz, &m);
		return;
	}
	if (lv_tick_get() - G.bw_from >= 1000u) {
		G.bw_active = false;
		band_go_kept(r, G.bw_band);
	}
}

//
// The band's registers (2026-12-08, core addition 57): a long press on the band name
// reads the three band stacking registers of the band the receiver is on and lists them
// as the rig's BAND STACKING REGISTER screen does; a pick goes there, frequency and mode
// (the rig keeps duplex and tone per band)
//

static void on_reg_chosen_line(int line, void *ud)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	const int *map = ud;
	const int idx = line >= 0 && line < 3 && map != NULL ? map[line] : -1;
	const struct radio_band_stack *b;

	if (r == NULL || idx < 0 || idx > 2)
		return;
	b = &G.rl[idx];
	if (!b->valid)
		return;
	{
		const struct radio_mode m = { .valid = b->mode_num >= 0, .num = b->mode_num, .data = b->data,
			.filter = b->filter };

		band_go(G.rl_band, b->freq_hz, &m);
		if (G.ops.band_stack_apply != NULL)
			(void)G.ops.band_stack_apply(G.ops.ctx, b);	/* addition 61: its tone and duplex */
	}
}

static const char *mode_name_of(const struct rig_def *r, int num)
{
	for (size_t i = 0; i < r->n_modes; i++)
		if (r->modes[i].num == num)
			return r->modes[i].name;
	return "?";
}

// The three answers in (or 1.5 s gone): the list, the registers that answered
static void regs_wait_check(void)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	static char texts[3][40];
	const char *names[3];
	int map[3];
	size_t n = 0;
	int have = 0;

	if (!G.rl_active)
		return;
	if (r == NULL || G.ops.get_band_stack_regs == NULL) {
		G.rl_active = false;
		return;
	}
	(void)G.ops.get_band_stack_regs(G.ops.ctx, G.rl);
	for (int i = 0; i < 3; i++)
		if (G.rl[i].bsr == G.rl_bsr && G.rl[i].reg == i + 1)
			have++;
	if (have < 3 && lv_tick_get() - G.rl_from < 1500u)
		return;
	G.rl_active = false;
	for (int i = 0; i < 3; i++) {
		const struct radio_band_stack *b = &G.rl[i];
		char f[32];

		if (b->bsr != G.rl_bsr || b->reg != i + 1 || !b->valid)
			continue;
		fmt_freq(f, sizeof(f), b->freq_hz);
		snprintf(texts[n], sizeof(texts[n]), "%d  %s  %s%s", i + 1, f, mode_name_of(r, b->mode_num),
			b->data != 0 ? "-D" : "");
		names[n] = texts[n];
		map[n] = i;
		n++;
	}
	if (n == 0)
		return;
	// The list's lines map to registers (one that did not answer is left out)
	{
		static int G_MAP[3];

		memcpy(G_MAP, map, sizeof(G_MAP));
		ui_chooser_open(r->bands[G.rl_band].name, names, n, -1, on_reg_chosen_line, G_MAP);
	}
}

static void on_band_long(lv_event_t *e)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	const struct radio_rx *rx = &G.st.rx[act_rx()];
	int b;

	(void)e;
	if (r == NULL || G.ops.read_band_stack_reg == NULL || !rx->freq_valid[0])
		return;
	b = band_of(rx->freq_hz[0]);
	if (b < 0 || r->bands[b].bsr <= 0)
		return;
	for (int reg = 1; reg <= 3; reg++)
		G.ops.read_band_stack_reg(G.ops.ctx, r->bands[b].bsr, reg);
	G.rl_active = true;
	G.rl_band = b;
	G.rl_bsr = r->bands[b].bsr;
	G.rl_from = lv_tick_get();
}

// The other receiver's band (addition 45, 47): the IC-9700 transmits on MAIN, so the
// band chosen goes to MAIN, as the rig's CHANGE: with MAIN selected the bands exchanged
// (VFO Swap M/S, 07 B0), with SUB selected MAIN (already on it) selected; no frequency
// set. Else the band's last frequency (or its start)
static void on_band_chosen(int idx, void *ud)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	int b;

	(void)ud;
	if (r == NULL || idx < 0 || (size_t)idx >= G_BAND_N)
		return;
	b = G_BAND_IDX[idx];
	if (band_of_other(r, b)) {
		if (act_rx() == 0 && G.ops.send_cmd != NULL && rigfile_cmd(r, "VFO Swap M/S") != NULL &&
				G.ops.send_cmd(G.ops.ctx, "VFO Swap M/S") == 0)
			return;
		select_other_rx();
		return;
	}
	// Where this session was on the band: back there in that mode (2026-12-08). The rig's
	// band stacking register only for a band not visited yet: the IC-9700 / IC-7851 store
	// a band in it only on their own band keys, not when a client sets a frequency on
	// another band, so 2 m came back as an old 145.575 USB in place of 144.300 USB
	if (kept_band(r, b) >= 0) {
		band_go_kept(r, b);
		return;
	}
	// The rig's band stacking register of the band (frequency and mode); band_wait_check
	// applies the answer
	if (r->bands[b].bsr > 0 && G.ops.read_band_stack != NULL && G.ops.get_band_stack != NULL) {
		struct radio_band_stack bs;
		uint32_t seq = 0;

		(void)G.ops.get_band_stack(G.ops.ctx, &bs, &seq);
		if (G.ops.read_band_stack(G.ops.ctx, r->bands[b].bsr) == 0) {
			G.bw_active = true;
			G.bw_band = b;
			G.bw_bsr = r->bands[b].bsr;
			G.bw_seq = seq;
			G.bw_from = lv_tick_get();
			return;
		}
	}
	band_go_kept(r, b);
}

// The rig file's bands, each name once, by frequency (2026-11-21: in the rig file's
// order, which runs top down, >> went a band lower), into G_BAND_IDX; the line of the
// band the receiver is on, -1 none
static int band_list(void)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	const int cur = G.st.rx[act_rx()].freq_valid[0] ? band_of(G.st.rx[act_rx()].freq_hz[0]) : -1;
	int sel = -1;
	size_t i;
	size_t j;

	G_BAND_N = 0;
	if (r == NULL)
		return -1;
	for (i = 0; i < r->n_bands && i < RIG_MAX_BANDS && G_BAND_N < UI_CHOOSER_MAX; i++) {
		bool dup = false;

		for (j = 0; j < G_BAND_N; j++)
			if (strcmp(r->bands[G_BAND_IDX[j]].name, r->bands[i].name) == 0)
				dup = true;
		if (dup || r->bands[i].name[0] == '\0')
			continue;
		G_BAND_IDX[G_BAND_N++] = (int)i;
	}

	// By start frequency (insertion sort: some twenty bands)
	for (i = 1; i < G_BAND_N; i++) {
		const int k = G_BAND_IDX[i];

		for (j = i; j > 0 && r->bands[G_BAND_IDX[j - 1]].start > r->bands[k].start; j--)
			G_BAND_IDX[j] = G_BAND_IDX[j - 1];
		G_BAND_IDX[j] = k;
	}

	for (i = 0; i < G_BAND_N && cur >= 0; i++)
		if (strcmp(r->bands[G_BAND_IDX[i]].name, r->bands[cur].name) == 0)
			sel = (int)i;
	return sel;
}

static void on_band(lv_event_t *e)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	const char *names[UI_CHOOSER_MAX];
	const int sel = band_list();
	size_t i;

	(void)e;
	if (r == NULL || G_BAND_N == 0)
		return;
	for (i = 0; i < G_BAND_N; i++)
		names[i] = r->bands[G_BAND_IDX[i]].name;
	ui_chooser_open("Band", names, G_BAND_N, sel, on_band_chosen, NULL);
}

//
// << and >> above < and > (2026-11-21): the band below / above, round, to its last
// frequency (as the band button); outside the bands the nearest one that way.
// 2026-12-02: without the general coverage band (one whose range holds other bands:
// the IC-705's Gen, 10 kHz - 470 MHz). It sorts first, so >> from 70 cm and << from
// 2200 m went to it, to its start (10 kHz) the rig refuses: the bands did not go round.
// The rig's band keys leave it out too (GENE is a key of its own); the chooser keeps it
// 2026-12-03 (addition 45): also without the band the other receiver is on (IC-9700)
//

static bool band_general(const struct rig_def *r, int b)
{
	for (size_t j = 0; j < G_BAND_N; j++) {
		const int o = G_BAND_IDX[j];

		if (o != b && r->bands[b].start <= r->bands[o].start && r->bands[b].end >= r->bands[o].end &&
				strcmp(r->bands[o].name, r->bands[b].name) != 0)
			return true;
	}
	return false;
}

static void on_band_step(lv_event_t *e)
{
	const int dir = lv_event_get_target(e) == G.l_band_up ? 1 : -1;
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	const uint64_t f = G.st.rx[act_rx()].freq_hz[0];
	int step[UI_CHOOSER_MAX];	/* chooser lines of the bands stepped through, by start */
	int cur = -1;	/* the highest band that starts at or below f */
	bool inside = false;	/* f is within that band, not in the gap above it */
	int sel;
	int n = 0;
	int i;

	(void)band_list();	/* fills G_BAND_IDX / G_BAND_N, sorted by start */
	if (r == NULL || G_BAND_N == 0)
		return;
	for (i = 0; i < (int)G_BAND_N; i++)
		if (!band_general(r, G_BAND_IDX[i]) && !band_of_other(r, G_BAND_IDX[i]))
			step[n++] = i;
	if (n == 0)
		return;

	// 2026-11-21: in GEN (outside the ham bands) band up / down jumped to the lowest /
	// highest band; then down from a gap (27 MHz: between 12m and 10m) skipped the band
	// below. Stepping ignores band membership (band_of matched a wide GEN entry): the band
	// we are on is the highest whose start is at or below f
	for (i = 0; i < n; i++)
		if (r->bands[G_BAND_IDX[step[i]]].start <= f) {
			cur = i;
			inside = f <= r->bands[G_BAND_IDX[step[i]]].end;
		}

	// 2026-12-03: the band we are on by name where known: a band read still waiting, the
	// band last gone to while still on its frequency (the rig's band stacking register can
	// hold one outside the rig file's band: 70 cm at 440+, << went to 70 cm again), else
	// any rig file entry holding f (the list keeps one entry per name)
	{
		int known = G.bw_active ? G.bw_band : G.went_hz != 0 && f == G.went_hz ? G.went_band : band_of(f);

		for (i = 0; known >= 0 && i < n; i++)
			if (strcmp(r->bands[G_BAND_IDX[step[i]]].name, r->bands[known].name) == 0) {
				cur = i;
				inside = true;
				break;
			}
	}

	if (cur < 0)
		sel = dir > 0 ? 0 : n - 1;	/* below every band: up to the lowest, down wraps to the highest */
	else if (!inside && dir < 0)
		sel = cur;	/* in the gap above cur: down lands on cur, not the band below it */
	else
		sel = (cur + dir + n) % n;	/* inside cur, or up: the next band that way */

	on_band_chosen(step[sel], NULL);
}

//
// The frequency (2026-11-18): a tap on the upper half of a digit adds one there, on the
// lower half takes one off; a hold opens the keypad. The arrows left and right:
// a tuning step down / up, repeating while held
//

static void on_freq_digit(lv_event_t *e)
{
	lv_indev_t *in = lv_indev_active();
	const char *txt = lv_label_get_text(G.l_freq);
	lv_point_t p;
	lv_point_t rel;
	lv_area_t a;
	uint64_t f = G.st.rx[act_rx()].freq_hz[0];
	uint64_t step = 1;
	uint32_t i;
	size_t k;

	(void)e;
	if (G.hold_done || in == NULL || !G.st.rx[act_rx()].freq_valid[0] || G.ops.get_lock(G.ops.ctx))
		return;
	lv_indev_get_point(in, &p);
	lv_obj_get_coords(G.l_freq, &a);
	rel.x = p.x - a.x1;
	rel.y = p.y - a.y1;
	i = lv_label_get_letter_on(G.l_freq, &rel, false);
	if (i >= strlen(txt) || txt[i] < '0' || txt[i] > '9')
		return;
	for (k = i + 1; txt[k] != '\0'; k++)
		if (txt[k] >= '0' && txt[k] <= '9')
			step *= 10;
	if (rel.y < (a.y2 - a.y1) / 2)
		f += step;
	else if (f > step)
		f -= step;
	G.ops.set_freq(G.ops.ctx, band_wrap(G.st.rx[act_rx()].freq_hz[0], f));	/* within the band (addition 45) */
}

static void on_freq_arrow(lv_event_t *e)
{
	if (!G.ops.get_lock(G.ops.ctx))
		G.ops.tune(G.ops.ctx, lv_event_get_target(e) == G.l_left ? -1 : 1);
}

static void on_step(lv_event_t *e)
{
	static char texts[C_N_STEPS][16];
	const char *names[C_N_STEPS];
	const uint32_t cur = G.ops.get_step(G.ops.ctx);
	int sel = -1;
	size_t i;

	(void)e;
	for (i = 0; i < C_N_STEPS; i++) {
		fmt_step(texts[i], sizeof(texts[i]), C_STEPS[i]);
		names[i] = texts[i] + 5;
		if (C_STEPS[i] == cur)
			sel = (int)i;
	}
	ui_chooser_open("Tuning step", names, C_N_STEPS, sel, on_step_chosen, NULL);
}

//
// Value choosers driven by the rig file lists: name of the rig command,
// value list from the definition
//

// The receiver a per-receiver command is about (2026-12-05): on a rig whose command is a
// Command29 one (785x, 7610, 7760: each receiver its own) the selected receiver, else -1
// (the rig's one value). ATT showed MAIN's and SUB's in turn on an IC-785x
static int cmd_rx(const char *type)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	const struct rig_cmd *c = r != NULL ? rigfile_cmd(r, type) : NULL;

	if (c == NULL || !c->cmd29 || r->receivers < 2 || G.ops.set_value_rx == NULL)
		return -1;
	return G.st.rx_selected.valid && G.st.rx_selected.value != 0 ? 1 : 0;
}

// The value shown: the selected receiver's where known, else the rig's last answer
static const struct radio_value *rx_shown(const char *type, size_t off, const struct radio_value *rig_wide)
{
	const int rx = cmd_rx(type);
	const struct radio_value *v;

	if (rx < 0 || rx >= RADIO_MAX_RX)
		return rig_wide;
	v = (const struct radio_value *)(const void *)((const char *)&G.st.rx[rx] + off);
	return v->valid ? v : rig_wide;
}

#define ATT_SHOWN() rx_shown("Attenuator Status", offsetof(struct radio_rx, attenuator), &G.st.attenuator)
#define PRE_SHOWN() rx_shown("Preamp Status", offsetof(struct radio_rx, preamp), &G.st.preamp)

// The filter width shown: the selected receiver's own where known, else the rig's last
// answer. The rig-wide value is whichever receiver answered last: on a two-receiver rig the
// AM passband swapped with SUB's narrow one (2026-12-08)
static const struct radio_value *fw_shown(void)
{
	const struct radio_value *v = &G.st.rx[act_rx()].filter_width;

	return v->valid ? v : &G.st.filter_width;
}

struct value_choice {
	const char *cmd;
	int values[UI_CHOOSER_MAX];
};

static struct value_choice G_VC;

static void on_value_chosen(int idx, void *ud)
{
	const int rx = cmd_rx(G_VC.cmd);

	(void)ud;
	if (idx < 0 || idx >= UI_CHOOSER_MAX)
		return;
	if (rx >= 0) {	/* the selected receiver's (Command29 rigs) */
		G.ops.set_value_rx(G.ops.ctx, G_VC.cmd, rx, G_VC.values[idx]);
		if (G.ops.get_value_rx != NULL)
			G.ops.get_value_rx(G.ops.ctx, G_VC.cmd, rx);
	} else {
		G.ops.set_value(G.ops.ctx, G_VC.cmd, G_VC.values[idx]);
	}
}

static void choose_named(const char *title, const char *cmd, const struct rig_named *list, size_t n,
		const struct radio_value *cur)
{
	const char *names[UI_CHOOSER_MAX];
	size_t i;
	int sel = -1;

	G_VC.cmd = cmd;
	for (i = 0; i < n && i < UI_CHOOSER_MAX; i++) {
		names[i] = list[i].name;
		G_VC.values[i] = list[i].num;
		if (cur->valid && cur->value == list[i].num)
			sel = (int)i;
	}
	ui_chooser_open(title, names, i, sel, on_value_chosen, NULL);
}

// The selected receiver's frequency, 0 while not known (addition 81: the steps it takes)
static uint64_t act_hz(void)
{
	const struct radio_rx *rx = &G.st.rx[act_rx()];

	return rx->freq_valid[0] ? rx->freq_hz[0] : 0;
}

// No attenuator on this band (the rig file's AttenuatorMaxHz, 2026-12-08): the IC-705 has
// none above 4 m; its picker offered -20 dB there, which the rig did not take
static bool att_na(void)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	struct rig_named l[RIG_MAX_SIMPLE];

	return r != NULL && r->n_attenuators > 0 && rigfile_attenuators_at(r, act_hz(), l) == 0;
}

// The steps the rig takes on this band (core addition 81: the IC-7110 10 dB and one
// preamp on V / UHF; the picker offered 20 dB and P.AMP 2 there, which the rig refused)
static void on_att(lv_event_t *e)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	struct rig_named l[RIG_MAX_SIMPLE];
	size_t n;

	(void)e;
	if (r == NULL)
		return;
	n = rigfile_attenuators_at(r, act_hz(), l);
	if (n > 0)
		choose_named("Attenuator", "Attenuator Status", l, n, ATT_SHOWN());
}

// Step 2 (2026-11-15): the line over the spectrum is the other receiver; a tap makes it
// the active one on the rig (VFO Main/Sub Band 0 main, 1 sub), the scope with it (Scope
// Main/Sub). Tuning, mode and filter then go there: Icom's selected receiver
static void select_other_rx(void)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	const int to = G.st.rx_selected.valid && G.st.rx_selected.value != 0 ? 0 : 1;

	if (r == NULL || rigfile_cmd(r, "VFO Main/Sub Band") == NULL)
		return;
	G.ops.set_value(G.ops.ctx, "VFO Main/Sub Band", to);
	if (rigfile_cmd(r, "Scope Main/Sub") != NULL)
		G.ops.set_value(G.ops.ctx, "Scope Main/Sub", to);
}

static void on_sub_tap(lv_event_t *e)
{
	(void)e;
	select_other_rx();
}

// The active receiver and dual watch, asked once a second on a dual watch rig: the rig
// file does not poll the first and polls the second at medium priority only, so a
// switch made on the rig showed late (2026-11-15)
static void rxsel_poll(void)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	const uint32_t t = lv_tick_get();

	if (G.ops.get_value == NULL || !G.st.rig_valid || r == NULL || r->receivers < 2 ||
			(int32_t)(t - G.rxsel_next) < 0)
		return;
	if (rigfile_cmd(r, "VFO Main/Sub Band") != NULL)
		G.ops.get_value(G.ops.ctx, "VFO Main/Sub Band");
	if (rigfile_cmd(r, "VFO Dual Watch") != NULL)
		G.ops.get_value(G.ops.ctx, "VFO Dual Watch");
	// The selected receiver's AGC (2026-11-22): the rig files poll AGC for the main only, or
	// both into one value; a switch of receiver or a change on the rig shows within a second
	if (agc_rx() >= 0 && G.ops.get_value_rx != NULL)
		G.ops.get_value_rx(G.ops.ctx, "AGC Status", agc_rx());
	G.rxsel_next = t + 1000u;
}

// DW: dual watch on / off on the rig (VFO Dual Watch 1 / 0); the rig file polls it, the
// set reads it back
static void on_dw(lv_event_t *e)
{
	const bool on = G.st.dual_watch.valid && G.st.dual_watch.value != 0;

	(void)e;
	G.ops.set_value(G.ops.ctx, "VFO Dual Watch", on ? 0 : 1);
}

// SPLIT / DUP in the AGC row (2026-11-20, 2026-12-06): always there on a rig with
// Split/Duplex, dim while off, amber while on. A tap: split on goes off; else on a rig
// with a duplex offset (Send Freq Offset: IC-9700, IC-705) DUP- / DUP+ / off in turn,
// elsewhere split on. A long press: the duplex offset with duplex on, else the split TX
// frequency (split switched on with it), both on the keypad in MHz
static bool has_duplex(void)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);

	return r != NULL && rigfile_cmd(r, "Send Freq Offset") != NULL;
}

static void on_split(lv_event_t *e)
{
	const int dd = dup_dir_of(&G.st.split);

	(void)e;
	if (split_on())
		G.ops.set_value(G.ops.ctx, "Split/Duplex", 0x00);
	else if (has_duplex())
		G.ops.set_value(G.ops.ctx, "Split/Duplex", dd == 0 ? 0x11 : dd < 0 ? 0x12 : 0x10);
	else
		G.ops.set_value(G.ops.ctx, "Split/Duplex", 0x01);
}

static void on_offset_entered(uint64_t hz, void *ud)
{
	(void)ud;
	if (hz > 0 && hz < 100000000u)
		G.ops.set_value(G.ops.ctx, "Send Freq Offset", (int)hz);
}

static void on_split_tx_entered(uint64_t hz, void *ud)
{
	(void)ud;
	if (hz == 0 || G.ops.set_other_freq == NULL || G.ops.set_other_freq(G.ops.ctx, hz) != 0)
		return;
	if (!split_on())
		G.ops.set_value(G.ops.ctx, "Split/Duplex", 0x01);
}

static void on_split_long(lv_event_t *e)
{
	(void)e;
	if (dup_dir_of(&G.st.split) != 0 && has_duplex())
		ui_keypad_open("Duplex offset (MHz)", on_offset_entered, NULL);
	else if (G.ops.set_other_freq != NULL)
		ui_keypad_open("Split TX (MHz)", on_split_tx_entered, NULL);
}

//
// TONE (2026-12-06): in FM in place of AGC. The selected receiver's repeater tone and
// tone squelch as one function, as the rig's TONE key: OFF, TONE (the tone sent), TSQL
// (sent and squelched on); TSQL set after TONE off. A long press: the CTCSS tone
//

static const int C_CTCSS[] = {
	670, 693, 719, 744, 770, 797, 825, 854, 885, 915, 948, 974, 1000, 1035, 1072, 1109, 1148,
	1188, 1230, 1273, 1318, 1365, 1413, 1462, 1514, 1567, 1598, 1622, 1655, 1679, 1713, 1738,
	1773, 1799, 1835, 1862, 1899, 1928, 1966, 1995, 2035, 2065, 2107, 2181, 2257, 2291, 2336,
	2418, 2503, 2541
};
#define C_CTCSS_N	(sizeof(C_CTCSS) / sizeof(C_CTCSS[0]))

#define TONE_SHOWN() rx_shown("Repeater Tone", offsetof(struct radio_rx, tone), &G.st.tone)
#define TSQL_SHOWN() rx_shown("Repeater TSQL", offsetof(struct radio_rx, tsql), &G.st.tsql)
#define TONE_F_SHOWN() rx_shown("Tone Frequency", offsetof(struct radio_rx, tone_freq), &G.st.tone_freq)
#define TSQL_F_SHOWN() rx_shown("TSQL Frequency", offsetof(struct radio_rx, tsql_freq), &G.st.tsql_freq)

// The rig's one tone squelch function (Tone Squelch Type, 16 5D: IC-9700, IC-705): 00 OFF,
// 01 TONE, 02 TSQL, 03 DTCS, 06-09 the split ones. Set with the two switches (16 42 /
// 16 43) the rig was left in TONE (T) / TSQL (R): the tone sent, but also squelched until
// one came back, and a repeater that wants 77 Hz in and sends none stayed silent
// (2026-12-08). Rigs without it: the two switches
#define TTYPE_SHOWN() rx_shown("Tone Squelch Type", offsetof(struct radio_rx, tone_type), &G.st.tone_type)

static bool has_tone_type(void)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);

	return r != NULL && rigfile_cmd(r, "Tone Squelch Type") != NULL;
}

// 0 off, 1 TONE, 2 TSQL; 3 something else of the rig's function (DTCS, TONE (T) / TSQL
// (R), ...), named by tone_other()
static int tone_func(void)
{
	const struct radio_value *tsql = TSQL_SHOWN();
	const struct radio_value *tone = TONE_SHOWN();

	if (has_tone_type()) {
		const struct radio_value *t = TTYPE_SHOWN();

		if (!t->valid || t->value == 0)
			return 0;
		return t->value == 1 || t->value == 2 ? t->value : 3;
	}
	if (tsql->valid && tsql->value != 0)
		return 2;
	return tone->valid && tone->value != 0 ? 1 : 0;
}

static const char *tone_other(void)
{
	static const char *const C_NAMES[] = { "OFF", "TONE", "TSQL", "DTCS", "", "", "DTCS(T)", "T/DTCS",
		"D/TSQL", "T/TSQL" };
	const struct radio_value *t = TTYPE_SHOWN();

	return t->valid && t->value >= 0 && t->value <= 9 && C_NAMES[t->value][0] != '\0' ? C_NAMES[t->value] : "TONE?";
}

// OFF -> TONE -> TSQL -> OFF; anything else of the rig's function -> OFF
static void on_tone(lv_event_t *e)
{
	const int f = tone_func();

	(void)e;
	if (has_tone_type()) {
		G.ops.set_value(G.ops.ctx, "Tone Squelch Type", f == 0 ? 1 : f == 1 ? 2 : 0);
		return;
	}
	if (f == 0) {
		G.ops.set_value(G.ops.ctx, "Repeater Tone", 1);
	} else if (f == 1) {
		G.ops.set_value(G.ops.ctx, "Repeater Tone", 0);
		G.ops.set_value(G.ops.ctx, "Repeater TSQL", 1);
	} else {
		G.ops.set_value(G.ops.ctx, "Repeater TSQL", 0);
	}
}

static void on_tone_chosen(int idx, void *ud)
{
	(void)ud;
	if (idx < 0 || (size_t)idx >= C_CTCSS_N)
		return;
	G.ops.set_value(G.ops.ctx, tone_func() == 2 ? "TSQL Frequency" : "Tone Frequency", C_CTCSS[idx]);
}

static void on_tone_long(lv_event_t *e)
{
	static char texts[C_CTCSS_N][16];
	const char *names[C_CTCSS_N];
	const struct radio_value *cur = tone_func() == 2 ? TSQL_F_SHOWN() : TONE_F_SHOWN();
	int sel = -1;

	(void)e;
	for (size_t i = 0; i < C_CTCSS_N; i++) {
		snprintf(texts[i], sizeof(texts[i]), "%d.%d", C_CTCSS[i] / 10, C_CTCSS[i] % 10);
		names[i] = texts[i];
		if (cur->valid && cur->value == C_CTCSS[i])
			sel = (int)i;
	}
	ui_chooser_open(tone_func() == 2 ? "TSQL tone (Hz)" : "Tone (Hz)", names, C_CTCSS_N, sel, on_tone_chosen, NULL);
}

static void on_pre(lv_event_t *e)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	struct rig_named l[RIG_MAX_SIMPLE];
	size_t n;

	(void)e;
	if (r == NULL)
		return;
	n = rigfile_preamps_at(r, act_hz(), l);	/* addition 81: P.AMP 2 on HF / 50 MHz only */
	if (n > 0)
		choose_named("Preamp", "Preamp Status", l, n, PRE_SHOWN());
}

//
// Antenna (2026-12-14): ANT1 ... the rig file's Max (IC-785x and 7760 ANT1-4), and on the
// long press ANT-RX I/O OFF / A / B (16 53, IC-785x: RX Antenna settable with Max 2) or
// else RX-ANT of the antenna in use (12 aa rr, where the rig sends that byte)
//

#define ANT_SHOWN() rx_shown("Antenna", offsetof(struct radio_rx, antenna), &G.st.antenna)
#define ANT_RX_SHOWN() rx_shown("Antenna", offsetof(struct radio_rx, antenna_rx), &G.st.antenna_rx)
#define RX_IO_SHOWN() rx_shown("RX Antenna", offsetof(struct radio_rx, rx_antenna), &G.st.rx_antenna)

static const struct rig_cmd *ant_cmd(void)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);

	return r != NULL ? rigfile_cmd(r, "Antenna") : NULL;
}

static const struct rig_cmd *rx_io_cmd(void)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	const struct rig_cmd *c = r != NULL ? rigfile_cmd(r, "RX Antenna") : NULL;

	return c != NULL && c->set && c->max >= 2 ? c : NULL;
}

// The selected receiver's where the command is per receiver, as the choosers
static void set_shown(const char *type, int value)
{
	const int rx = cmd_rx(type);

	if (rx >= 0)
		G.ops.set_value_rx(G.ops.ctx, type, rx, value);
	else
		G.ops.set_value(G.ops.ctx, type, value);
}

static void on_ant(lv_event_t *e)
{
	const struct rig_cmd *c = ant_cmd();
	const struct radio_value *v = ANT_SHOWN();
	const int last = c != NULL && c->max > 0 ? c->max : 1;

	(void)e;
	if (c == NULL || !c->set)
		return;
	set_shown("Antenna", v->valid && v->value >= 0 && v->value < last ? v->value + 1 : 0);
}

static void on_ant_long(lv_event_t *e)
{
	const struct rig_cmd *io = rx_io_cmd();
	const struct radio_value *v;

	(void)e;
	if (io != NULL) {	/* the 785x refuses RX-ANT (12 aa 01) with I/O A set */
		v = RX_IO_SHOWN();
		set_shown("RX Antenna", v->valid && v->value >= 0 && v->value < io->max ? v->value + 1 : 0);
	} else if (ant_cmd() != NULL && ANT_RX_SHOWN()->valid) {
		v = ANT_RX_SHOWN();
		G.ops.set_value(G.ops.ctx, RIG_RX_ANT, v->value != 0 ? 0 : 1);
	}
}

//
// AGC Status names. Icom: 1 FAST, 2 MID, 3 SLOW. The X6100 (libx6100
// x6100_trx CI-V map) puts AUTO on 2 and reads OFF as 0; OFF cannot be
// set over CI-V (rig file range 1-3), so it is shown but not offered.
//

static const char *const *agc_names(void)
{
	static const char *const icom[] = { "OFF", "FAST", "MID", "SLOW" };
	static const char *const x6100[] = { "OFF", "FAST", "AUTO", "SLOW" };

	return strcmp(G.st.model, "X6100") == 0 ? x6100 : icom;
}

static const char *agc_name(int v)
{
	static char buf[16];

	// The value padded to four (2026-12-08): AGC stays put, SLOW / FAST / MID / OFF end in one place
	snprintf(buf, sizeof(buf), "AGC %4s", v >= 0 && v <= 3 ? agc_names()[v] : "?");
	return buf;
}

//
// The rig on / off (2026-11-15): a tap on the rig name at the top; off asks again. Works
// in standby only when the rig keeps its LAN alive (its power on over LAN setting)
//

static void on_power_off_sure(int idx, void *ud)
{
	(void)ud;
	if (idx == 1 && G.ops.power != NULL)
		G.ops.power(G.ops.ctx, 0);
}

// The audio route of a two-channel stream (main left, sub right; 2026-11-20): by default
// the selected receiver on both sides, following MAIN / SUB; or as received, or one
// receiver on both. The choice: 0 follows, else AUDIO_ROUTE_* + 1
static const char *const C_ROUTES[] = { "Selected receiver (follows MAIN / SUB)", "Main left, sub right",
	"Main on both sides", "Sub on both sides" };
static const char *const C_ROUTE_SHORT[] = { "selected receiver", "main left, sub right", "main", "sub" };

// A rig with two receivers and dual watch in its rig file
static bool rig_has_dw(void)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);

	return r != NULL && r->receivers >= 2 && rigfile_cmd(r, "VFO Dual Watch") != NULL;
}

// The route for the choice now, sent when it changed (each poll: the selected receiver
// moves with MAIN / SUB). Rigs without dual watch stay as received
static void route_follow(void)
{
	int want;

	if (G.ops.audio_route == NULL || !rig_has_dw())
		return;
	if (G.route == 0)
		want = G.st.rx_selected.valid && G.st.rx_selected.value != 0 ? AUDIO_ROUTE_SUB : AUDIO_ROUTE_MAIN;
	else
		want = G.route - 1;
	if (want != G.route_sent) {
		G.ops.audio_route(G.ops.ctx, want);
		G.route_sent = want;
	}
}

static void on_route_chosen(int idx, void *ud)
{
	(void)ud;
	if (idx < 0 || idx > 3)
		return;
	G.route = idx;
	route_follow();
}

static void on_power_chosen(int idx, void *ud)
{
	static const char *const C_SURE[] = { "No", "Yes, power off" };

	(void)ud;
	if (idx >= 0 && idx < MENU_N && G.menu[idx] == MENU_AUDIO) {
		ui_chooser_open("Audio (two receivers)", C_ROUTES, 4, G.route, on_route_chosen, NULL);
		return;
	}
	if (G.ops.power == NULL)
		return;
	if (idx == 0)
		G.ops.power(G.ops.ctx, 1);
	else if (idx == 1)
		ui_chooser_open("Power off the rig?", C_SURE, 2, 1, on_power_off_sure, NULL);	/* Yes the default (2026-12-19) */
}

// The overlay's Power on (a rig in standby answers nothing, so no state comes)
static void on_overlay_power_on(lv_event_t *e)
{
	(void)e;
	if (G.ops.power != NULL && G.ops.power(G.ops.ctx, 1) == 0)
		G.power_on_sent = true;
}

static void on_model(lv_event_t *e)
{
	// Power on / off and, for two receivers, the audio route (the test tone went,
	// 2026-11-20: it had done its job, the mic chain is known good)
	static const char *names[MENU_N];
	static char audio[64];
	size_t n = 0;

	(void)e;
	G.menu[n] = MENU_POWER_ON;
	names[n++] = "Power on";
	G.menu[n] = MENU_POWER_OFF;
	names[n++] = "Power off";
	if (G.ops.audio_route != NULL && rig_has_dw()) {
		snprintf(audio, sizeof(audio), "Audio: %s", C_ROUTE_SHORT[G.route]);
		G.menu[n] = MENU_AUDIO;
		names[n++] = audio;
	}
	ui_chooser_open("Rig", names, n, -1, on_power_chosen, NULL);
}

//
// AGC per receiver (2026-11-22): on a rig whose AGC Status is a Command29 command (785x,
// 7610, 7760: each receiver its own) the AGC row shows, sets and asks the selected
// receiver's; elsewhere the rig's one AGC as before
//

// The receiver the AGC row is about, -1 the rig's one AGC
static int agc_rx(void)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	const struct rig_cmd *c = r != NULL ? rigfile_cmd(r, "AGC Status") : NULL;

	if (c == NULL || !c->cmd29 || r->receivers < 2 || G.ops.set_value_rx == NULL)
		return -1;
	return G.st.rx_selected.valid && G.st.rx_selected.value != 0 ? 1 : 0;
}

// The AGC shown: the selected receiver's where known, else the rig's last answer
static const struct radio_value *agc_shown(void)
{
	const int rx = agc_rx();

	return rx >= 0 && rx < RADIO_MAX_RX && G.st.agc_rx[rx].valid ? &G.st.agc_rx[rx] : &G.st.agc;
}

static void on_agc_chosen(int idx, void *ud)
{
	const int rx = agc_rx();

	(void)ud;
	if (idx < 0 || idx > 2)
		return;
	if (rx >= 0) {
		G.ops.set_value_rx(G.ops.ctx, "AGC Status", rx, idx + 1);
		if (G.ops.get_value_rx != NULL)
			G.ops.get_value_rx(G.ops.ctx, "AGC Status", rx);	/* its answer for that receiver */
	} else {
		G.ops.set_value(G.ops.ctx, "AGC Status", idx + 1);
	}
}

static void on_agc(lv_event_t *e)
{
	const char *const *n = agc_names();
	const char *names[] = { n[1], n[2], n[3] };
	const struct radio_value *a = agc_shown();

	(void)e;
	ui_chooser_open(agc_rx() == 1 ? "AGC (sub)" : agc_rx() == 0 ? "AGC (main)" : "AGC", names, 3,
			a->valid ? a->value - 1 : -1, on_agc_chosen, NULL);
}

static void on_span_chosen(int idx, void *ud)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);

	(void)ud;
	if (r != NULL && idx >= 0 && (size_t)idx < r->n_spans)
		G.ops.set_span(G.ops.ctx, r->spans[idx].freq);
}

static void on_scope_mode(lv_event_t *e)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	const char *names[UI_CHOOSER_MAX];
	size_t i;
	int sel = -1;

	(void)e;
	if (r == NULL)
		return;
	for (i = 0; i < r->n_spans && i < UI_CHOOSER_MAX; i++) {
		names[i] = r->spans[i].name;
		if (G.st.rx[act_rx()].scope.span_hz.valid && (int)r->spans[i].freq == G.st.rx[act_rx()].scope.span_hz.value)
			sel = (int)i;
	}
	ui_chooser_open("Span", names, i, sel, on_span_chosen, NULL);
}

static void on_scope_mode_long(lv_event_t *e)
{
	(void)e;
	// Long press: centre <-> fixed
	if (G.st.rx[act_rx()].scope.mode.valid)
		G.ops.set_value(G.ops.ctx, "Scope Mode", G.st.rx[act_rx()].scope.mode.value == 0 ? 1 : 0);
}

//
// Keypad entry: refused unless inside one of the rig file bands
//

static void on_freq_entered(uint64_t hz, void *ud)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	size_t i;

	(void)ud;
	if (r == NULL)
		return;
	for (i = 0; i < r->n_bands; i++) {
		if (hz >= r->bands[i].start && hz <= r->bands[i].end) {
			G.ops.set_freq(G.ops.ctx, hz);
			return;
		}
	}
}

//
// The keypad opens after a hold of C_KEYPAD_HOLD_MS on F-INP or on the digits (2026-12-31;
// was a tap on F-INP, and LVGL's 0.4 s on the digits: tuning by taps on a digit opened it)
//
static void on_keypad_hold(lv_event_t *e)
{
	if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
		G.hold_tick = lv_tick_get();
		G.hold_done = false;
	} else if (!G.hold_done && lv_tick_elaps(G.hold_tick) >= C_KEYPAD_HOLD_MS) {
		G.hold_done = true;
		ui_keypad_open("F-INP (MHz)", on_freq_entered, NULL);
	}
}

static void add_keypad_hold(lv_obj_t *o)
{
	lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb(o, on_keypad_hold, LV_EVENT_PRESSED, NULL);
	lv_obj_add_event_cb(o, on_keypad_hold, LV_EVENT_PRESSING, NULL);
}

// VOL (2026-11-18): a short tap mutes RX and TX (silence in place of the mic) or ends
// it; a long press opens the volume slider (a change there ends the mute)
static void set_mute(bool on)
{
	G.muted = on;
	G.ops.set_volume(G.ops.ctx, on ? 0 : G.volume);
	if (G.ops.tx_mute != NULL)
		G.ops.tx_mute(G.ops.ctx, on ? 1 : 0);
}

static void on_vol_changed(int value, void *ud)
{
	(void)ud;
	G.volume = (uint8_t)value;
	if (G.muted)
		set_mute(false);
	else
		G.ops.set_volume(G.ops.ctx, G.volume);
}

static void on_vol(lv_event_t *e)
{
	(void)e;
	set_mute(!G.muted);
}

// RX gain under the volume (2026-12-12): in dB, 0 to +24 (100-1600 %), live; the app keeps
// it in the connection
static unsigned int rx_gain_pct(int db)
{
	return (unsigned int)lrint(100.0 * pow(10.0, db / 20.0));
}

static int rx_gain_db(unsigned int pct)
{
	return (int)lrint(20.0 * log10((pct < 100u ? 100u : pct) / 100.0));
}

static void rx_gain_text(int db, char *out, size_t size)
{
	snprintf(out, size, "+%d dB", db);
}

static void on_rx_gain_changed(int db, void *ud)
{
	(void)ud;
	G.rx_gain = rx_gain_pct(db);
	if (G.ops.set_rx_gain != NULL)
		G.ops.set_rx_gain(G.ops.ctx, G.rx_gain);
}

void ui_volume_open(void)
{
	ui_slider_open("Volume", 0, 255, G.volume, on_vol_changed, NULL);
	if (G.ops.set_rx_gain != NULL)
		ui_slider_add("RX gain", 0, 24, rx_gain_db(G.rx_gain), on_rx_gain_changed, NULL, rx_gain_text);
}

static void on_vol_long(lv_event_t *e)
{
	(void)e;
	ui_volume_open();
}

static void on_lock(lv_event_t *e)
{
	(void)e;
	G.ops.set_lock(G.ops.ctx, !G.ops.get_lock(G.ops.ctx));
}

//
// ATU button: short press the tuner in / out (Tuner/ATU Status 1 / 0, no transmission),
// long press a tune cycle (transmits: only with TX available). Each asks the tuner state
// back once, so the button follows at once also where the rig file does not poll it
//

// After a press the tuner is asked every 0.5 s (atu_poll): for 1.5 s after in / out, and
// after a tune until the rig no longer reports TUNING (at least 1.5 s, at most 30 s)
static void atu_watch(bool tune)
{
	const uint32_t t = lv_tick_get();

	G.atu_from = t;
	G.atu_until = t + (tune ? 30000u : 1500u);
	G.atu_next = t;
	G.atu_tune = tune;
}

// The rig file is in and has no tuner (IC-9700, 2026-11-15): no ATU button, no polling.
// Before the rig file the button stays as ATU ?
static bool rig_no_tuner(void)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);

	return r != NULL && rigfile_cmd(r, "Tuner/ATU Status") == NULL;
}

// Also without a press (the TUNER key on the rig, a tune started there; Icom does not
// announce the tuner as it does the frequency): asked once a second, every 0.5 s while
// the rig reports TUNING. One small CI-V query a second, next to the scope and audio
static void atu_poll(void)
{
	const uint32_t t = lv_tick_get();
	uint32_t every = 1000u;

	if (G.ops.get_value == NULL || !G.st.rig_valid || rig_no_tuner())
		return;

	if (G.atu_until != 0 && ((uint32_t)(t - G.atu_from) >= 30000u || (int32_t)(t - G.atu_until) >= 0
			|| (G.atu_tune && (uint32_t)(t - G.atu_from) >= 1500u && G.st.tuner.valid && G.st.tuner.value != 2)))
		G.atu_until = 0;

	if (G.atu_until != 0 || (G.st.tuner.valid && G.st.tuner.value == 2))
		every = 500u;

	if ((int32_t)(t - G.atu_next) >= 0) {
		G.ops.get_value(G.ops.ctx, "Tuner/ATU Status");
		G.atu_next = t + every;
	}
}

static void on_atu(lv_event_t *e)
{
	const bool on = G.st.tuner.valid && G.st.tuner.value != 0;

	(void)e;
	G.ops.set_value(G.ops.ctx, "Tuner/ATU Status", on ? 0 : 1);
	atu_watch(false);
}

static void on_tune(lv_event_t *e)
{
	(void)e;
	if (!G.info.tx_available || session_tx_inhibited(&G.st, NULL))	/* addition 86 */
		return;
	G.ops.atu_tune(G.ops.ctx);
	G.tune_asked = true;
	G.tune_asked_t = lv_tick_get();
	atu_watch(true);
}

//
// PTT: hold to talk. Released on finger up, on the press being lost
// (finger slides off), and by the platform (background, focus loss)
//

static void on_ptt(lv_event_t *e)
{
	const lv_event_code_t code = lv_event_get_code(e);

	if (code == LV_EVENT_PRESSED) {
		if (G.ops.ptt(G.ops.ctx, 1) == 0)
			G.ptt_held = true;
	} else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
		ui_release_ptt();
	}
}

void ui_release_ptt(void)
{
	if (G.ptt_held) {
		G.ptt_held = false;
		G.ops.ptt(G.ops.ctx, 0);
	}
}

void ui_set_volume(uint8_t volume)
{
	G.volume = volume;
	G.ops.set_volume(G.ops.ctx, volume);
}

void ui_set_rx_gain(unsigned int pct)
{
	G.rx_gain = pct < 100u ? 100u : pct > 1600u ? 1600u : pct;
}

//
// Scope touch: tap tunes to the point, horizontal drag tunes by steps
//

static void on_scope_tap(uint64_t hz, void *ud)
{
	const uint32_t step = G.ops.get_step(G.ops.ctx);

	(void)ud;
	if (step > 1)
		hz = (hz + step / 2) / step * step;
	G.ops.set_freq(G.ops.ctx, hz);
}

static void on_scope_drag(int steps, void *ud)
{
	(void)ud;
	G.ops.tune(G.ops.ctx, steps);
}

//
// Layout
//

//
// The VFO label (2026-11-18): per rig as its file has it. Two receivers with one VFO
// each (785x, 7760, 7610): MAIN / SUB; two with two each (9700): MAIN A ... SUB B; one
// with two (705, 7300, X6100): VFO A / B. A tap: the choice of what the rig has; main /
// sub with VFO Main/Sub Band (read back), A / B with VFO A / B Select (no read-back:
// the last chosen here)
//

static bool rig_has_ms(void)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);

	return r != NULL && r->receivers >= 2 && rigfile_cmd(r, "VFO Main/Sub Band") != NULL;
}

static bool rig_has_ab(void)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);

	return r != NULL && r->vfos >= 2 && rigfile_cmd(r, "VFO A Select") != NULL &&
			rigfile_cmd(r, "VFO B Select") != NULL;
}

static void vfo_text(char *buf, size_t n)
{
	const bool sub = G.st.rx_selected.valid && G.st.rx_selected.value != 0;
	const bool split = split_on();

	if (rig_has_ms() && rig_has_ab())
		snprintf(buf, n, "%s %s%s", sub ? "SUB" : "MAIN", G.vfo_b[sub ? 1 : 0] ? "B" : "A", split ? " SPLIT" : "");
	else if (rig_has_ms())
		snprintf(buf, n, "%s%s", sub ? "SUB" : "MAIN", split ? " SPLIT" : "");
	else
		snprintf(buf, n, "VFO %s%s", G.vfo_b[0] ? "B" : "A", split ? " SPLIT" : "");
}

static const char *const C_VFO_MSAB[] = { "MAIN A", "MAIN B", "SUB A", "SUB B" };
static const char *const C_VFO_MS[] = { "MAIN", "SUB" };
static const char *const C_VFO_AB[] = { "VFO A", "VFO B" };

static void on_vfo_chosen(int idx, void *ud)
{
	const bool ms = rig_has_ms(), ab = rig_has_ab();
	int sub = -1, b = -1;

	(void)ud;
	if (idx < 0)
		return;
	if (ms && ab) {
		sub = idx / 2;
		b = idx % 2;
	} else if (ms) {
		sub = idx;
	} else {
		b = idx;
	}

	// Main / sub first (the scope with it, as the tap on the sub line), then A / B on it
	if (sub >= 0) {
		G.ops.set_value(G.ops.ctx, "VFO Main/Sub Band", sub);
		if (rigfile_cmd(G.ops.get_rig(G.ops.ctx), "Scope Main/Sub") != NULL)
			G.ops.set_value(G.ops.ctx, "Scope Main/Sub", sub);
	}
	if (b >= 0 && G.ops.send_cmd != NULL && G.ops.send_cmd(G.ops.ctx, b ? "VFO B Select" : "VFO A Select") == 0)
		G.vfo_b[sub >= 0 ? sub : (G.st.rx_selected.valid && G.st.rx_selected.value != 0)] = b != 0;
}

static void on_vfo(lv_event_t *e)
{
	const bool ms = rig_has_ms(), ab = rig_has_ab();
	const bool sub = G.st.rx_selected.valid && G.st.rx_selected.value != 0;

	(void)e;
	if (ms && ab)
		ui_chooser_open("Receiver / VFO", C_VFO_MSAB, 4, (sub ? 2 : 0) + (G.vfo_b[sub ? 1 : 0] ? 1 : 0), on_vfo_chosen, NULL);
	else if (ms)
		ui_chooser_open("Receiver", C_VFO_MS, 2, sub ? 1 : 0, on_vfo_chosen, NULL);
	else if (ab)
		ui_chooser_open("VFO", C_VFO_AB, 2, G.vfo_b[0] ? 1 : 0, on_vfo_chosen, NULL);
}

static void build_status(lv_obj_t *scr)
{
	lv_obj_t *r = box(scr, U(30), C_PANEL);

	G.l_rxtx = label(r, G.f_med, C_GREEN, "RX");
	lv_obj_align(G.l_rxtx, LV_ALIGN_LEFT_MID, U(8), 0);
	G.l_vfo = tap_label(r, G.f_small, C_TEXT, "VFO A", on_vfo);	/* tap: receiver / VFO */
	lv_obj_align(G.l_vfo, LV_ALIGN_LEFT_MID, U(52), 0);
	// OVF (2026-12-24) right of the widest VFO name: placed, nothing moves when it shows
	{
		lv_point_t sz;

		lv_text_get_size(&sz, "MAIN B", G.f_small, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
		G.l_ovf = label(r, G.f_small, C_RED, "");
		lv_obj_align(G.l_ovf, LV_ALIGN_LEFT_MID, U(52) + sz.x + U(10), 0);
	}
	G.l_model = tap_label(r, G.f_small, C_DIM, "", on_model);	/* tap: the rig on / off */
	lv_obj_align(G.l_model, LV_ALIGN_CENTER, 0, 0);
	G.l_link = label(r, G.f_small, C_DIM, "");
	// A fixed width, right-aligned: the UTC left of it moved when the latency went from two
	// to three digits (2026-11-20); a longer warning widens it while it shows
	{
		lv_point_t sz;

		lv_text_get_size(&sz, "9999 ms", G.f_small, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
		G.link_w = sz.x + 2;
	}
	lv_obj_set_style_text_align(G.l_link, LV_TEXT_ALIGN_RIGHT, 0);
	lv_obj_set_width(G.l_link, G.link_w);
	lv_obj_align(G.l_link, LV_ALIGN_RIGHT_MID, -U(8), 0);
	// UTC between the rig name and the latency (2026-11-18)
	G.l_utc = label(r, G.f_small, C_DIM, "");
	lv_obj_align(G.l_utc, LV_ALIGN_RIGHT_MID, -U(62), 0);
}

static void build_meter(lv_obj_t *scr)
{
	const int32_t face_w = U(C_METER_W);
	lv_obj_t *p = box(scr, U(C_METER_H), C_BG);

	G.vu = ui_meter_create(p, face_w, G.font.ttf, G.font.len);
	if (G.vu != NULL)
		lv_obj_align(ui_meter_obj(G.vu), LV_ALIGN_CENTER, 0, 0);
	G.l_pwr = tap_label(p, G.f_med, C_DIM, "", on_pwr);
	lv_obj_set_style_text_align(G.l_pwr, LV_TEXT_ALIGN_RIGHT, 0);	/* the watts under the % (2026-11-27) */
	lv_obj_align(G.l_pwr, LV_ALIGN_TOP_RIGHT, -U(8), U(6));
	lv_obj_add_flag(G.l_pwr, LV_OBJ_FLAG_HIDDEN);
	G.l_supply = label(p, G.f_med, C_DIM, "");
	lv_obj_align(G.l_supply, LV_ALIGN_TOP_LEFT, U(8), U(6));
	lv_obj_add_flag(G.l_supply, LV_OBJ_FLAG_HIDDEN);
}

static void build_freq(lv_obj_t *scr)
{
	lv_obj_t *r = box(scr, U(100), C_BG);	/* 76 + the << >> row (2026-11-21) */

	// The digits: a tap on a digit's upper / lower half adds / takes one there, a hold
	// opens the keypad (2026-11-18; was a tap)
	G.l_freq = label(r, G.f_freq, C_FREQ, "-.---.---");
	add_keypad_hold(G.l_freq);
	lv_obj_add_event_cb(G.l_freq, on_freq_digit, LV_EVENT_CLICKED, NULL);
	lv_obj_align(G.l_freq, LV_ALIGN_CENTER, 0, U(10));

	// The arrows: a tuning step down / up, repeating while held
	G.l_left = label(r, G.f_freq, C_DIM, "<");
	G.l_right = label(r, G.f_freq, C_DIM, ">");
	lv_obj_align(G.l_left, LV_ALIGN_LEFT_MID, U(6), U(10));
	lv_obj_align(G.l_right, LV_ALIGN_RIGHT_MID, -U(6), U(10));
	lv_obj_add_flag(G.l_left, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_flag(G.l_right, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_ext_click_area(G.l_left, U(10));
	lv_obj_set_ext_click_area(G.l_right, U(10));
	lv_obj_add_event_cb(G.l_left, on_freq_arrow, LV_EVENT_SHORT_CLICKED, NULL);
	lv_obj_add_event_cb(G.l_left, on_freq_arrow, LV_EVENT_LONG_PRESSED_REPEAT, NULL);
	lv_obj_add_event_cb(G.l_right, on_freq_arrow, LV_EVENT_SHORT_CLICKED, NULL);
	lv_obj_add_event_cb(G.l_right, on_freq_arrow, LV_EVENT_LONG_PRESSED_REPEAT, NULL);
	// MAIN / SUB: the active receiver, top left of the frequency box (dual watch rigs)
	G.l_active = label(r, G.f_small, C_DIM, "");
	lv_obj_align(G.l_active, LV_ALIGN_TOP_LEFT, U(48), U(2));
	lv_obj_add_flag(G.l_active, LV_OBJ_FLAG_HIDDEN);
	// << and >> above < and >: a band down / up (2026-11-21)
	G.l_band_dn = tap_label(r, G.f_large, C_ACCENT, "<<", on_band_step);
	G.l_band_up = tap_label(r, G.f_large, C_ACCENT, ">>", on_band_step);
	lv_obj_align(G.l_band_dn, LV_ALIGN_TOP_LEFT, U(8), U(0));
	lv_obj_align(G.l_band_up, LV_ALIGN_TOP_RIGHT, -U(8), U(0));
	lv_obj_set_ext_click_area(G.l_band_dn, U(8));
	lv_obj_set_ext_click_area(G.l_band_up, U(8));
	// F-INP between them: the keypad, held as the digits (2026-12-11); lit while pressed. The
	// digits come last on top: where its touch area reaches over them, they get the tap
	G.l_finp = label(r, G.f_large, C_ACCENT, "F-INP");
	add_keypad_hold(G.l_finp);
	lv_obj_set_style_text_color(G.l_finp, lv_color_hex(C_TEXT), LV_STATE_PRESSED);
	lv_obj_align(G.l_finp, LV_ALIGN_TOP_MID, 0, U(0));
	lv_obj_set_ext_click_area(G.l_finp, U(8));
	lv_obj_move_foreground(G.l_freq);

	r = row(scr, U(32));
	// MODE: a tap the mode chooser, a long press in DV the D-STAR routes (2026-12-10)
	G.l_mode = label(r, G.f_large, C_ACCENT, "---");
	lv_obj_add_flag(G.l_mode, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_ext_click_area(G.l_mode, U(8));
	lv_obj_add_event_cb(G.l_mode, on_mode, LV_EVENT_SHORT_CLICKED, NULL);
	lv_obj_add_event_cb(G.l_mode, on_mode_long, LV_EVENT_LONG_PRESSED, NULL);
	// FIL: a tap the next filter, a long press its width (short click: no cycle after it)
	G.l_filter = label(r, G.f_large, C_ACCENT, "FIL-");
	lv_obj_add_flag(G.l_filter, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_ext_click_area(G.l_filter, U(8));
	lv_obj_add_event_cb(G.l_filter, on_filter, LV_EVENT_SHORT_CLICKED, NULL);
	lv_obj_add_event_cb(G.l_filter, on_filter_long, LV_EVENT_LONG_PRESSED, NULL);
	G.l_step = tap_label(r, G.f_large, C_ACCENT, "STEP", on_step);
	// BAND: a tap the band list, a long press the band's registers (short click: no list after it)
	G.l_band = label(r, G.f_large, C_ACCENT, "BAND");
	lv_obj_add_flag(G.l_band, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_ext_click_area(G.l_band, U(8));
	lv_obj_add_event_cb(G.l_band, on_band, LV_EVENT_SHORT_CLICKED, NULL);
	lv_obj_add_event_cb(G.l_band, on_band_long, LV_EVENT_LONG_PRESSED, NULL);
	// Fixed widths, the widest text each shows (2026-12-08: USB / FIL1 / STEP 1 / 2m moved
	// as their texts changed, as the AGC row did); a longer one still widens its own. Step
	// and band right-aligned: the unit ("Hz", "kHz") and the band's "m" stay put as the
	// value changes (2m / 70cm / 23cm, 1 Hz / 100 Hz / 12.5 kHz)
	{
		static const char *const mode[] = { "USB-D", "LSB-D", "RTTY-R", "PSK-R", "CW-R", "AM-D", "FM-D", "WFM" };
		static const char *const fil[] = { "FIL1", "FIL2", "FIL3" };
		static const char *const step[] = { "100 Hz", "8.333 kHz", "12.5 kHz", "6.25 kHz", "100 kHz" };
		static const char *const band[] = { "2200m", "630m", "160m", "70cm", "23cm", "GEN" };

		fix_width(G.l_mode, G.f_large, mode, sizeof(mode) / sizeof(mode[0]));
		lv_obj_set_style_text_align(G.l_mode, LV_TEXT_ALIGN_RIGHT, 0);	/* USB / FM / RTTY-R end in one place */
		fix_width(G.l_filter, G.f_large, fil, sizeof(fil) / sizeof(fil[0]));
		fix_width(G.l_step, G.f_large, step, sizeof(step) / sizeof(step[0]));
		lv_obj_set_style_text_align(G.l_step, LV_TEXT_ALIGN_RIGHT, 0);
		fix_width(G.l_band, G.f_large, band, sizeof(band) / sizeof(band[0]));
		lv_obj_set_style_text_align(G.l_band, LV_TEXT_ALIGN_RIGHT, 0);
	}

	r = row(scr, U(28));
	G.l_agc = tap_label(r, G.f_med, C_TEXT, "", on_agc);
	// TONE in FM, where AGC stands otherwise (Icom fixes AGC in FM): a tap OFF / TONE /
	// TSQL, a long press the CTCSS tone (short click: no step after it)
	G.l_tone = label(r, G.f_med, C_DIM, "");
	lv_obj_add_flag(G.l_tone, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_ext_click_area(G.l_tone, U(8));
	lv_obj_add_event_cb(G.l_tone, on_tone, LV_EVENT_SHORT_CLICKED, NULL);
	lv_obj_add_event_cb(G.l_tone, on_tone_long, LV_EVENT_LONG_PRESSED, NULL);
	lv_obj_add_flag(G.l_tone, LV_OBJ_FLAG_HIDDEN);
	G.l_att = tap_label(r, G.f_med, C_TEXT, "", on_att);
	G.l_pre = tap_label(r, G.f_med, C_TEXT, "", on_pre);
	G.l_dw = tap_label(r, G.f_med, C_DIM, "", on_dw);
	lv_obj_add_flag(G.l_dw, LV_OBJ_FLAG_HIDDEN);
	G.l_sql = tap_label(r, G.f_med, C_DIM, "", on_sql);
	lv_obj_add_flag(G.l_sql, LV_OBJ_FLAG_HIDDEN);
	// SPLIT / DUP: a tap switches (split off, or DUP- / DUP+ / off where the rig has duplex),
	// a long press the split TX frequency or the duplex offset on the keypad (2026-12-06)
	G.l_split = label(r, G.f_med, C_DIM, "");
	lv_obj_add_flag(G.l_split, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_ext_click_area(G.l_split, U(8));
	lv_obj_add_event_cb(G.l_split, on_split, LV_EVENT_SHORT_CLICKED, NULL);
	lv_obj_add_event_cb(G.l_split, on_split_long, LV_EVENT_LONG_PRESSED, NULL);
	lv_obj_add_flag(G.l_split, LV_OBJ_FLAG_HIDDEN);
	// ANT: a tap the next antenna, a long press RX-I/O OFF / A / B (IC-785x) or RX-ANT
	// (IC-7610, 7760), as wfba2's ANT key (2026-12-14)
	G.l_ant = label(r, G.f_med, C_DIM, "");
	lv_obj_add_flag(G.l_ant, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_ext_click_area(G.l_ant, U(8));
	lv_obj_add_event_cb(G.l_ant, on_ant, LV_EVENT_SHORT_CLICKED, NULL);
	lv_obj_add_event_cb(G.l_ant, on_ant_long, LV_EVENT_LONG_PRESSED, NULL);
	lv_obj_add_flag(G.l_ant, LV_OBJ_FLAG_HIDDEN);
	// Fixed widths, right-aligned (2026-11-22, 2026-12-08: the row did not shift as a text
	// changed); f_med till agc_row_fit finds the visible tags do not fit
	agc_row_font(G.f_med);
}

static void build_scope(lv_obj_t *scr, int32_t spec_h, int32_t wf_h)
{
	struct ui_scope_cfg c;

	memset(&c, 0, sizeof(c));
	c.w = G.w;
	c.spec_h = spec_h;
	c.wf_h = wf_h;
	c.font = G.f_small;
	c.on_tap = on_scope_tap;
	c.on_drag = on_scope_drag;
	c.drag_px_per_step = U(10);
	// about 1.5 design pixels per scope line: 3 px on a 1080 wide phone
	c.wf_line_h = U(1.5f) > 1 ? U(1.5f) : 1;
	ui_scope_create(&G.scope, scr, &c);

	G.l_scope_mode = tap_label(G.scope.spec, G.f_small, C_ACCENT, "", on_scope_mode);
	lv_obj_add_event_cb(G.l_scope_mode, on_scope_mode_long, LV_EVENT_LONG_PRESSED, NULL);
	lv_obj_align(G.l_scope_mode, LV_ALIGN_TOP_RIGHT, -U(6), U(2));

	// The other receiver while dual watch is on: over the top left of the spectrum, on a
	// dark strip, so it costs no height (a row would take it from the scope on every rig)
	G.l_sub = tap_label(G.scope.spec, G.f_med, C_SUB, "", on_sub_tap);
	lv_obj_set_style_bg_color(G.l_sub, lv_color_hex(C_BG), 0);
	lv_obj_set_style_bg_opa(G.l_sub, LV_OPA_70, 0);
	lv_obj_set_style_pad_hor(G.l_sub, U(4), 0);
	lv_obj_align(G.l_sub, LV_ALIGN_TOP_LEFT, U(4), U(2));
	lv_obj_add_flag(G.l_sub, LV_OBJ_FLAG_HIDDEN);

	// Split: where TX goes, as x6100_trx's note (SPLIT TX 70.225.000 USB), amber on the
	// same strip; under the sub line while that shows (2026-11-20)
	G.l_txf = label(G.scope.spec, G.f_med, C_AMBER, "");
	lv_obj_set_style_bg_color(G.l_txf, lv_color_hex(C_BG), 0);
	lv_obj_set_style_bg_opa(G.l_txf, LV_OPA_70, 0);
	lv_obj_set_style_pad_hor(G.l_txf, U(4), 0);
	lv_obj_align(G.l_txf, LV_ALIGN_TOP_LEFT, U(4), U(2));
	lv_obj_add_flag(G.l_txf, LV_OBJ_FLAG_HIDDEN);

	// DV received (core addition 69): two lines over the bottom left of the spectrum, on
	// the same strip, above the frequency scale; in DV only (2026-12-11)
	G.l_dvrx = tap_label(G.scope.spec, G.f_med, C_DIM, "", on_dv_details);	/* a tap: the details (2026-12-14) */
	lv_obj_set_style_bg_color(G.l_dvrx, lv_color_hex(C_BG), 0);
	lv_obj_set_style_bg_opa(G.l_dvrx, LV_OPA_70, 0);
	lv_obj_set_style_pad_hor(G.l_dvrx, U(4), 0);
	lv_obj_align(G.l_dvrx, LV_ALIGN_BOTTOM_LEFT, U(4), -U(18));
	lv_obj_add_flag(G.l_dvrx, LV_OBJ_FLAG_HIDDEN);

	// FreeDV RADE (core addition 91, 2026-12-24): two lines at the same place as the DV
	// lines (RADE runs in USB, DV in DV); a tap: the FreeDV menu
	G.l_fdv = tap_label(G.scope.spec, G.f_med, C_DIM, "", on_fdv_lines);
	lv_obj_set_style_bg_color(G.l_fdv, lv_color_hex(C_BG), 0);
	lv_obj_set_style_bg_opa(G.l_fdv, LV_OPA_70, 0);
	lv_obj_set_style_pad_hor(G.l_fdv, U(4), 0);
	lv_obj_align(G.l_fdv, LV_ALIGN_BOTTOM_LEFT, U(4), -U(18));
	lv_obj_add_flag(G.l_fdv, LV_OBJ_FLAG_HIDDEN);

	// C4FM (core addition 96, 2027-01-02): two lines at the same place (the rig in FM), above
	// RADE's while both run; a tap: the C4FM menu
	G.l_c4fm = tap_label(G.scope.spec, G.f_med, C_DIM, "", on_c4fm_lines);
	lv_obj_set_style_bg_color(G.l_c4fm, lv_color_hex(C_BG), 0);
	lv_obj_set_style_bg_opa(G.l_c4fm, LV_OPA_70, 0);
	lv_obj_set_style_pad_hor(G.l_c4fm, U(4), 0);
	lv_obj_align(G.l_c4fm, LV_ALIGN_BOTTOM_LEFT, U(4), -U(18));
	lv_obj_add_flag(G.l_c4fm, LV_OBJ_FLAG_HIDDEN);

	// The route the rig transmits with (core addition 75, 2026-12-14): one line on its own
	// place above the two received lines, there whether a caller shows or not, so nothing
	// moves; amber for Echo / Info / Unlink (commands to the repeater, no QSO)
	G.l_dvtx = tap_label(G.scope.spec, G.f_med, C_ACCENT, "", on_dv_details);
	lv_obj_set_style_bg_color(G.l_dvtx, lv_color_hex(C_BG), 0);
	lv_obj_set_style_bg_opa(G.l_dvtx, LV_OPA_70, 0);
	lv_obj_set_style_pad_hor(G.l_dvtx, U(4), 0);
	lv_obj_align(G.l_dvtx, LV_ALIGN_BOTTOM_LEFT, U(4), -U(18) - 2 * lv_font_get_line_height(G.f_med) - U(4));
	lv_obj_add_flag(G.l_dvtx, LV_OBJ_FLAG_HIDDEN);

	// The caller card (core addition 78, 2026-12-16): in the place of the DV lines (bottom
	// left of the spectrum, which it hides while it shows: it carries the same),
	// a column: the call large with RX / HEARD, the message, position,
	// distance, the TX route, R1 / UR. A tap closes it till the next transmission
	G.dvc = lv_obj_create(G.scope.spec);
	lv_obj_remove_style_all(G.dvc);
	lv_obj_set_size(G.dvc, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
	lv_obj_set_style_bg_color(G.dvc, lv_color_hex(C_PANEL), 0);
	lv_obj_set_style_bg_opa(G.dvc, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(G.dvc, lv_color_hex(C_ACCENT), 0);
	lv_obj_set_style_border_width(G.dvc, U(3), 0);
	lv_obj_set_style_border_side(G.dvc, LV_BORDER_SIDE_LEFT, 0);
	lv_obj_set_style_radius(G.dvc, U(4), 0);
	lv_obj_set_style_pad_all(G.dvc, U(6), 0);
	lv_obj_set_style_pad_left(G.dvc, U(10), 0);
	lv_obj_set_style_pad_row(G.dvc, U(1), 0);
	lv_obj_set_flex_flow(G.dvc, LV_FLEX_FLOW_COLUMN);
	lv_obj_align(G.dvc, LV_ALIGN_BOTTOM_LEFT, U(4), -U(18));	/* the DV lines' place, growing up */
	lv_obj_add_flag(G.dvc, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_ext_click_area(G.dvc, U(8));
	lv_obj_add_event_cb(G.dvc, on_dv_card, LV_EVENT_CLICKED, NULL);
	{
		lv_obj_t *head = lv_obj_create(G.dvc);

		lv_obj_remove_style_all(head);
		lv_obj_set_size(head, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
		lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
		lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
		lv_obj_set_style_pad_column(head, U(8), 0);
		lv_obj_remove_flag(head, LV_OBJ_FLAG_CLICKABLE);
		G.dvc_call = label(head, G.f_large, C_TEXT, "");
		G.dvc_st = label(head, G.f_med, C_DIM, "");
	}
	G.dvc_body = label(G.dvc, G.f_med, C_TEXT, "");
	G.dvc_tx = label(G.dvc, G.f_med, C_ACCENT, "");
	G.dvc_rpt = label(G.dvc, G.f_med, C_DIM, "");
	lv_obj_add_flag(G.dvc, LV_OBJ_FLAG_HIDDEN);
}

static void build_bottom(lv_obj_t *scr)
{
	lv_obj_t *r = row(scr, U(72));

	lv_obj_set_style_bg_color(r, lv_color_hex(C_PANEL), 0);
	G.b_lock = button(r, U(84), U(52), "LOCK", 0x263241, &G.l_lock);
	lv_obj_add_event_cb(G.b_lock, on_lock, LV_EVENT_CLICKED, NULL);
	G.b_tune = button(r, U(84), U(52), "ATU", 0x263241, &G.l_tune);
	lv_obj_add_event_cb(G.b_tune, on_atu, LV_EVENT_SHORT_CLICKED, NULL);
	lv_obj_add_event_cb(G.b_tune, on_tune, LV_EVENT_LONG_PRESSED, NULL);
	G.b_vol = button(r, U(96), U(52), "VOL", 0x263241, &G.l_vol);
	lv_obj_add_event_cb(G.b_vol, on_vol, LV_EVENT_SHORT_CLICKED, NULL);
	lv_obj_add_event_cb(G.b_vol, on_vol_long, LV_EVENT_LONG_PRESSED, NULL);
	G.b_ptt = button(r, U(170), U(60), "PTT", 0x3a2328, &G.l_ptt);
	lv_obj_set_style_text_font(G.l_ptt, G.f_large, 0);
	lv_obj_add_event_cb(G.b_ptt, on_ptt, LV_EVENT_PRESSED, NULL);
	lv_obj_add_event_cb(G.b_ptt, on_ptt, LV_EVENT_RELEASED, NULL);
	lv_obj_add_event_cb(G.b_ptt, on_ptt, LV_EVENT_PRESS_LOST, NULL);
	// a finger sliding over the PTT button must not scroll anything
	lv_obj_remove_flag(G.b_ptt, LV_OBJ_FLAG_SCROLL_CHAIN);
}

static void build_overlay(lv_obj_t *scr)
{
	G.overlay = lv_obj_create(scr);
	lv_obj_remove_style_all(G.overlay);
	lv_obj_set_size(G.overlay, LV_PCT(100), LV_PCT(100));
	lv_obj_add_flag(G.overlay, LV_OBJ_FLAG_FLOATING);
	lv_obj_set_style_bg_color(G.overlay, lv_color_hex(0x000000), 0);
	lv_obj_set_style_bg_opa(G.overlay, LV_OPA_80, 0);
	G.l_overlay = label(G.overlay, G.f_large, C_TEXT, "");
	lv_label_set_long_mode(G.l_overlay, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(G.l_overlay, LV_PCT(90));
	lv_obj_set_style_text_align(G.l_overlay, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_center(G.l_overlay);

	// Power on while the rig gives no state (in standby it answers nothing, and this
	// overlay covered the rig name that opens the power menu, 2026-11-15)
	G.b_power_on = button(G.overlay, U(220), U(60), "Power on", 0x1f5d3a, NULL);
	lv_obj_align(G.b_power_on, LV_ALIGN_CENTER, 0, U(110));
	lv_obj_add_event_cb(G.b_power_on, on_overlay_power_on, LV_EVENT_CLICKED, NULL);
	lv_obj_add_flag(G.b_power_on, LV_OBJ_FLAG_HIDDEN);
}

int ui_create(lv_display_t *disp, const struct ui_ops *ops, const struct ui_font_data *font,
		int32_t inset_top, int32_t inset_bottom)
{
	lv_obj_t *scr;
	int32_t fixed;
	int32_t rest;

	memset(&G, 0, sizeof(G));
	G.ops = *ops;
	G.font = *font;
	G.w = lv_display_get_horizontal_resolution(disp);
	G.h = lv_display_get_vertical_resolution(disp);
	G.scale = (float)G.w / (float)C_DESIGN_W;
	G.volume = 128;
	G.last_mode = -1;
	state_load();	/* the steps kept (2026-11-22) */

	// A monospace font where the platform has one (2026-12-08, DroidSansMono on Android):
	// every character as wide as the next, so values do not move as they change; else
	// the proportional one
	{
		const void *ttf = font->mono != NULL ? font->mono : font->ttf;
		const size_t len = font->mono != NULL ? font->mono_len : font->len;

		G.f_small = lv_tiny_ttf_create_data(ttf, len, U(14));
		G.f_med = lv_tiny_ttf_create_data(ttf, len, U(17));
		G.f_tiny = lv_tiny_ttf_create_data(ttf, len, U(12));
		G.f_large = lv_tiny_ttf_create_data(ttf, len, U(22));
		// The frequency in the proportional font (2026-12-08): its digits are of one width
		// already, and in the monospace one it ran too wide
		G.f_freq = lv_tiny_ttf_create_data(font->ttf, font->len, U(64));
	}
	if (G.f_small == NULL || G.f_med == NULL || G.f_tiny == NULL || G.f_large == NULL || G.f_freq == NULL)
		return -1;
	ui_chooser_init(G.f_med, G.f_large, G.scale);

	scr = lv_display_get_screen_active(disp);
	lv_obj_remove_style_all(scr);
	lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
	lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
	lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
	lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_set_style_pad_top(scr, inset_top, 0);
	lv_obj_set_style_pad_bottom(scr, inset_bottom, 0);

	build_status(scr);
	build_meter(scr);
	build_freq(scr);

	// Spectrum about a third of the scope area, waterfall the rest, above the bottom bar
	fixed = U(30) + U(C_METER_H) + U(100) + U(32) + U(28) + U(72);	/* the frequency box 100: << >> (2026-11-21) */
	rest = G.h - inset_top - inset_bottom - fixed;
	if (rest < U(200))
		rest = U(200);
	build_scope(scr, rest * 2 / 5, rest - rest * 2 / 5);
	build_bottom(scr);
	build_overlay(scr);

	return 0;
}

void ui_destroy(void)
{
	ui_meter_destroy(G.vu);
	G.vu = NULL;
	ui_scope_destroy(&G.scope);
	if (G.f_small != NULL)
		lv_tiny_ttf_destroy(G.f_small);
	if (G.f_med != NULL)
		lv_tiny_ttf_destroy(G.f_med);
	if (G.f_large != NULL)
		lv_tiny_ttf_destroy(G.f_large);
	if (G.f_freq != NULL)
		lv_tiny_ttf_destroy(G.f_freq);
	if (G.f_tiny != NULL)
		lv_tiny_ttf_destroy(G.f_tiny);
	memset(&G, 0, sizeof(G));
}

//
// Meter: S in RX; Po and SWR in TX. Po full scale from the rig file's
// highest Power reading, rounded to 10 / 100 / 200 W
//

//
// TX power per band (2026-11-27: the IC-9700 showed 100 W on 23 cm, where it gives 10 W).
// The rig files' Po meter tables are in watts for the rig's strongest band; Icom's Po
// reading is relative to the full power of the band in use. So the watts are the table's
// times this band's Power over the strongest band's (both from the rig file's Bands)
//

// The TX frequency: the other VFO / receiver with split, else the receiver's
static uint64_t tx_freq(void)
{
	uint64_t f = 0;

	if (split_on() && other_freq(&f))
		return f;
	if (dup_tx(&f))
		return f;
	return G.st.rx[act_rx()].freq_valid[0] ? G.st.rx[act_rx()].freq_hz[0] : 0;
}

// The full power of the band TX is on, and of the strongest band, in W; 0 not known
static void band_powers(double *here, double *top)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	const uint64_t f = tx_freq();
	size_t i;

	*here = 0.0;
	*top = 0.0;
	if (r == NULL)
		return;
	for (i = 0; i < r->n_bands && i < RIG_MAX_BANDS; i++) {
		if (r->bands[i].power > *top)
			*top = r->bands[i].power;
		if (*here == 0.0 && f >= r->bands[i].start && f <= r->bands[i].end && r->bands[i].power > 0.0)
			*here = r->bands[i].power;
	}

	// A 10 W portable (IC-705, X6100) on its battery gives 5 W: Vd (the supply, read on
	// idle ticks, addition 30) under 10 V (2026-11-29: 10 W shown on the battery)
	{
		const struct radio_meter_value *vd = &G.st.meter[RADIO_METER_VD];

		if (*top > 0.0 && *top <= 10.0 && vd->valid && vd->cal > 1.0 && vd->cal < 10.0) {
			*here = *here > 5.0 ? 5.0 : *here;
			*top = *top > 5.0 ? 5.0 : *top;
		}
	}
}

// The meter's full scale: 5, 10, 100 or 200 W, from this band's power where the rig file
// has it, else from the top of its Po table
static double power_full_scale(void)
{
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	double top = 0.0;
	double here;
	double strongest;
	size_t i;

	band_powers(&here, &strongest);
	if (here > 0.0) {
		top = here;
	} else if (r != NULL) {
		for (i = 0; i < r->n_meters; i++)
			if (strcmp(r->meters[i].meter, "Power") == 0 && r->meters[i].actual > top)
				top = r->meters[i].actual;
	}
	if (top > 0.0 && top <= 6.0)
		return 5.0;	/* a portable on its battery */
	if (top <= 15.0)
		return 10.0;
	if (top <= 150.0)
		return 100.0;
	return 200.0;
}

// The watts an RF Power level (0-255) gives (2026-11-27; 2026-12-21 for the slider too):
// this band's full power from the rig file, a quarter of it in AM (Icom's AM carrier: 25 W
// of 100, 2.5 W of 10 on 23 cm); 0 % reads 0, a little under the rig's real minimum.
// -1 where the rig file does not give the band's power
static double pwr_w(int level)
{
	double here;
	double strongest;
	const struct radio_mode *tm = split_on() && other_mode() != NULL ? other_mode() : &G.st.rx[act_rx()].mode[0];
	const bool am = tm->valid && strncmp(tm->name, "AM", 2) == 0;

	band_powers(&here, &strongest);
	if (here <= 0.0)
		return -1.0;
	return here * (am ? 0.25 : 1.0) * (double)level / 255.0;
}

// The Po meter's watts for the band in use
static double po_watts(double table_w)
{
	double here;
	double strongest;

	band_powers(&here, &strongest);
	return here > 0.0 && strongest > 0.0 ? table_w * here / strongest : table_w;
}

// After a tune the result stays on the meter C_TUNE_HOLD_MS (2026-11-21: the SWR showed
// only a moment): the needle at 0 W, the last SWR below it
#define C_TUNE_HOLD_MS	4000u

static void update_meter(void)
{
	const bool tx = G.st.transmit.valid && G.st.transmit.value != 0;
	const bool tuning = G.st.tuner.valid && G.st.tuner.value == 2;
	const uint32_t t = lv_tick_get();
	const struct radio_meter_value *swr = &G.st.meter[RADIO_METER_SWR];

	if (G.vu == NULL)
		return;
	if (G.tune_asked && t - G.tune_asked_t >= 20000u)
		G.tune_asked = false;	/* the tune never came (refused): a later TX is not it */
	if ((G.tuning_was && !tuning) || (G.meter_tx_was && !tx && G.tune_asked)) {
		G.tune_asked = false;
		G.tune_hold_t = t != 0 ? t : 1;
	}
	G.meter_tx_was = tx;
	G.tuning_was = tuning;

	if (tx) {
		const struct radio_meter_value *po = &G.st.meter[RADIO_METER_POWER];

		if (swr->valid)
			G.tune_swr = swr->cal;
		ui_meter_tx(G.vu, po->valid ? po_watts(po->cal) : 0.0, swr->valid ? swr->cal : 1.0, power_full_scale());
	} else if (G.tune_hold_t != 0 && t - G.tune_hold_t < C_TUNE_HOLD_MS && G.tune_swr > 0.0) {
		ui_meter_tx(G.vu, 0.0, G.tune_swr, power_full_scale());
	} else {
		G.tune_hold_t = 0;
		ui_meter_rx(G.vu, G.st.meter[RADIO_METER_S].valid, G.st.meter[RADIO_METER_S].cal);
	}
}

static void set_text_if(lv_obj_t *l, const char *txt)
{
	if (strcmp(lv_label_get_text(l), txt) != 0)
		lv_label_set_text(l, txt);
}

static void update_lines(void)
{
	const struct radio_rx *rx = &G.st.rx[act_rx()];
	const struct radio_mode *m = &rx->mode[0];
	const struct rig_def *r = G.ops.get_rig(G.ops.ctx);
	const bool tx = G.st.transmit.valid && G.st.transmit.value != 0;
	const bool lock = G.ops.get_lock(G.ops.ctx);
	const char *why = NULL;	/* addition 86: why PTT is inhibited */
	char buf[64];
	size_t i;

	// Status bar
	set_text_if(G.l_rxtx, tx ? "TX" : "RX");
	// RX as RS-BA1 and wfba2 (core addition 82, 2026-12-20): white, green while a squelch is open
	lv_obj_set_style_text_color(G.l_rxtx, lv_color_hex(tx ? C_RED : rig_rx_busy(&G.st) ? C_GREEN : C_TEXT), 0);
	// OVF as wfba2's (2026-12-24): the rig's ADC overflow, read about twice a second, a
	// snapshot each time; shown 2 s after the last read that had it. Not while transmitting
	if (!tx && G.info.state == SESSION_CONNECTED && G.st.overflow.valid && G.st.overflow.value != 0)
		G.ovf_seen = lv_tick_get() != 0 ? lv_tick_get() : 1;
	set_text_if(G.l_ovf, !tx && G.info.state == SESSION_CONNECTED && G.ovf_seen != 0 &&
			lv_tick_elaps(G.ovf_seen) < 2000u ? "OVF" : "");
	// Addition 59 (2026-12-09): a rig refusing what it always answers (an IC-9700 in DV
	// gateway terminal mode: no scope, RF power, NB, ...) says so after its name, in amber
	if (G.st.rig_valid && G.st.refusing.valid && G.st.refusing.value == 1) {
		snprintf(buf, sizeof(buf), "%.32s refuses", G.st.model);	/* room up to the UTC: no more */
		set_text_if(G.l_model, buf);
		lv_obj_set_style_text_color(G.l_model, lv_color_hex(C_AMBER), 0);
	} else {
		set_text_if(G.l_model, G.st.rig_valid ? G.st.model : G.info.radio_name);
		lv_obj_set_style_text_color(G.l_model, lv_color_hex(C_DIM), 0);
	}
	// Audio (2026-11-18: now and then none on every rig): NO AUDIO when no packets came for
	// 2 s (the rig stopped sending), LATE when they come but are dropped as late (the
	// delay estimate; the session starts it afresh after 1 s, 2026-11-19), NO OUTPUT when
	// they come but the phone plays none (the ring overruns at about the full rate); not
	// while transmitting
	{
		const uint32_t t = lv_tick_get();
		bool warn = false;

		if (G.info.audio_packets != G.aud_pk || G.aud_t == 0 || tx || G.info.ptt) {
			G.aud_pk = G.info.audio_packets;
			G.aud_t = t;
		}
		if (G.info.audio_dropped_late != G.aud_dl) {
			G.aud_dl = G.info.audio_dropped_late;
			G.aud_dl_t = t;
		}
		if ((uint32_t)(t - G.ovr_t) >= 1000u) {
			G.no_output = G.info.audio_overrun_frames - G.ovr_prev > 20000u;
			G.ovr_prev = G.info.audio_overrun_frames;
			G.ovr_t = t;
		}

		if (G.info.state != SESSION_CONNECTED) {
			snprintf(buf, sizeof(buf), "%s", session_state_name(G.info.state));
		} else if ((uint32_t)(t - G.aud_t) > 500u && G.aud_dl_t != 0 && (uint32_t)(t - G.aud_dl_t) < 1000u) {
			snprintf(buf, sizeof(buf), "LATE %d ms", G.info.audio_lateness_ms);
			warn = true;
		} else if ((uint32_t)(t - G.aud_t) > 2000u) {
			snprintf(buf, sizeof(buf), "%s", "NO AUDIO");
			warn = true;
		} else if (G.no_output && !tx) {
			snprintf(buf, sizeof(buf), "%s", "NO OUTPUT");
			warn = true;
		} else {
			snprintf(buf, sizeof(buf), "%d ms", G.info.audio_latency_ms);
		}
		lv_obj_set_style_text_color(G.l_link, lv_color_hex(warn ? C_AMBER : C_DIM), 0);
	}
	set_text_if(G.l_link, buf);
	{
		lv_point_t sz;

		lv_text_get_size(&sz, buf, G.f_small, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
		lv_obj_set_width(G.l_link, sz.x + 2 > G.link_w ? sz.x + 2 : G.link_w);
		lv_obj_update_layout(G.l_link);
	}
	lv_obj_align_to(G.l_utc, G.l_link, LV_ALIGN_OUT_LEFT_MID, -U(10), 0);	/* UTC left of it */

	// Frequency, mode, filter, step. While transmitting with split the frequency, mode and
	// band show the TX side, as the rig and x6100_trx do (2026-11-20); the step per mode
	// and the band's last frequency stay with the receiver
	uint64_t tx_hz = 0;
	// Our PTT let go: the RX side at once, not when the rig's TX state is polled a moment
	// later (2026-11-20); TX keyed at the rig or by another client still shows
	if (G.ptt_was && !G.info.ptt)
		G.ptt_release_t = lv_tick_get() != 0 ? lv_tick_get() : 1;
	G.ptt_was = G.info.ptt;
	const bool tx_shown = G.info.ptt || (tx && (G.ptt_release_t == 0 || lv_tick_get() - G.ptt_release_t >= 1500u));
	// Duplex TX is MAIN's (addition 46): on the big display only with MAIN selected, else on
	// the MAIN line below
	const bool show_tx = tx_shown && ((split_on() && other_freq(&tx_hz)) || (act_rx() == 0 && dup_tx(&tx_hz)));
	const struct radio_mode *dm = show_tx && split_on() && other_mode() != NULL ? other_mode() : m;

	if (show_tx || rx->freq_valid[0]) {
		fmt_freq(buf, sizeof(buf), show_tx ? tx_hz : rx->freq_hz[0]);
		set_text_if(G.l_freq, buf);
	}
	lv_obj_set_style_text_color(G.l_freq, lv_color_hex(lock ? C_DIM : C_FREQ), 0);
	if (dm->valid) {
		snprintf(buf, sizeof(buf), "%s%s", dm->name, dm->data ? "-D" : "");
		set_text_fixed(G.l_mode, buf);
	}
	if (m->valid) {
		snprintf(buf, sizeof(buf), "%s", strcmp(m->name, "WFM") == 0 ? "WIDE" :
			(m->filter_name[0] != '\0' ? m->filter_name : "FIL"));	/* WFM: one fixed filter */
		set_text_fixed(G.l_filter, buf);
	}
	mode_step_follow();
	fmt_step_row(buf, sizeof(buf), G.ops.get_step(G.ops.ctx));
	set_text_fixed(G.l_step, buf);

	// The band: its name (BAND outside the rig file's bands), its last frequency kept
	{
		const int b = rx->freq_valid[0] ? band_of(rx->freq_hz[0]) : -1;
		const int bs = show_tx ? band_of(tx_hz) : b;	/* shown: the TX band while keyed with split */

		if (b >= 0) {
			G.band_hz[b] = rx->freq_hz[0];
			G.band_mode[b] = rx->mode[0];
		}
		if (bs >= 0)
			set_text_fixed(G.l_band, r->bands[bs].name);
		else
			set_text_fixed(G.l_band, "GEN");	/* outside the rig file's bands */
	}

	// AGC, attenuator, preamp, split: hidden when the rig has none
	{
		// In FM TONE in place of AGC (2026-12-06), where the rig has repeater tones
		const struct radio_mode *sm = &G.st.rx[act_rx()].mode[0];
		const bool fm = sm->valid && strncmp(sm->name, "FM", 2) == 0 && r != NULL &&
			rigfile_cmd(r, "Repeater Tone") != NULL;

		if (fm) {
			const int f = tone_func();
			const struct radio_value *hz = f == 2 ? TSQL_F_SHOWN() : TONE_F_SHOWN();
			char t[32];

			if (f == 3)
				snprintf(t, sizeof(t), "%s", tone_other());	/* DTCS, T/TSQL, ...: a tap goes OFF */
			else if (hz->valid)
				snprintf(t, sizeof(t), "%s %d.%d", f == 2 ? "TSQL" : "TONE", hz->value / 10, hz->value % 10);
			else
				snprintf(t, sizeof(t), "%s", f == 2 ? "TSQL" : "TONE");
			set_text_fixed(G.l_tone, f == 0 ? "TONE OFF" : t);
			lv_obj_set_style_text_color(G.l_tone, lv_color_hex(f != 0 ? C_AMBER : C_DIM), 0);
			lv_obj_remove_flag(G.l_tone, LV_OBJ_FLAG_HIDDEN);
			lv_obj_add_flag(G.l_agc, LV_OBJ_FLAG_HIDDEN);
		} else {
			lv_obj_add_flag(G.l_tone, LV_OBJ_FLAG_HIDDEN);
			if (agc_shown()->valid) {	/* the selected receiver's on a per-receiver AGC rig */
				lv_obj_remove_flag(G.l_agc, LV_OBJ_FLAG_HIDDEN);
				set_text_fixed(G.l_agc, agc_name(agc_shown()->value));
			} else {
				lv_obj_add_flag(G.l_agc, LV_OBJ_FLAG_HIDDEN);
			}
		}
	}

	// The selected receiver's where each receiver has its own (2026-12-05)
	const struct radio_value *att = ATT_SHOWN();
	const struct radio_value *pre = PRE_SHOWN();

	if (att_na()) {	/* no attenuator on this band (IC-705 above 4 m) */
		set_text_fixed(G.l_att, "ATT N/A");
		lv_obj_set_style_text_color(G.l_att, lv_color_hex(C_DIM), 0);
		lv_obj_remove_flag(G.l_att, LV_OBJ_FLAG_HIDDEN);
	} else if (att->valid && r != NULL) {
		const char *name = "ATT";

		for (i = 0; i < r->n_attenuators; i++)
			if (r->attenuators[i].num == att->value)
				name = r->attenuators[i].name;
		snprintf(buf, sizeof(buf), att->value ? "ATT %s" : "ATT OFF", name);
		set_text_fixed(G.l_att, buf);
		lv_obj_set_style_text_color(G.l_att, lv_color_hex(att->value ? C_AMBER : C_DIM), 0);
		lv_obj_remove_flag(G.l_att, LV_OBJ_FLAG_HIDDEN);
	} else {
		lv_obj_add_flag(G.l_att, LV_OBJ_FLAG_HIDDEN);
	}

	if (pre->valid) {
		snprintf(buf, sizeof(buf), pre->value ? "PRE %d" : "PRE OFF", pre->value);
		set_text_fixed(G.l_pre, buf);
		lv_obj_set_style_text_color(G.l_pre, lv_color_hex(pre->value ? C_AMBER : C_DIM), 0);
		lv_obj_remove_flag(G.l_pre, LV_OBJ_FLAG_HIDDEN);
	} else {
		lv_obj_add_flag(G.l_pre, LV_OBJ_FLAG_HIDDEN);
	}

	if (ant_cmd() != NULL && ANT_SHOWN()->valid) {
		const struct radio_value *a = ANT_SHOWN();
		const struct radio_value *io = RX_IO_SHOWN();
		const bool rx_ant = ANT_RX_SHOWN()->valid && ANT_RX_SHOWN()->value != 0;
		const bool rx_io = rx_io_cmd() != NULL && io->valid && io->value > 0;

		// ANT2 RX: RX-ANT on; ANT1 IO-A / IO-B: the 785x's ANT-RX I/O. Amber where the
		// receive path leaves the antenna in use
		snprintf(buf, sizeof(buf), "ANT%d%s%s", a->value + 1, rx_ant ? " RX" : "",
				rx_io ? (io->value == 1 ? " IO-A" : " IO-B") : "");
		set_text_fixed(G.l_ant, buf);
		lv_obj_set_style_text_color(G.l_ant, lv_color_hex(rx_ant || rx_io ? C_AMBER : C_DIM), 0);
		lv_obj_remove_flag(G.l_ant, LV_OBJ_FLAG_HIDDEN);
	} else {
		lv_obj_add_flag(G.l_ant, LV_OBJ_FLAG_HIDDEN);
	}

	if (r != NULL && rigfile_cmd(r, "Split/Duplex") != NULL) {
		const int dd = dup_dir_of(&G.st.split);	/* the selected band's: a tap sets it */
		const bool sp = split_on() || dd != 0;

		// Duplex: DUP+ / DUP- there (a tap switches split on, as on the rig)
		set_text_if(G.l_split, dd > 0 ? "DUP+" : dd < 0 ? "DUP-" : "SPLIT");
		lv_obj_set_style_text_color(G.l_split, lv_color_hex(sp ? C_AMBER : C_DIM), 0);
		lv_obj_remove_flag(G.l_split, LV_OBJ_FLAG_HIDDEN);
	} else {
		lv_obj_add_flag(G.l_split, LV_OBJ_FLAG_HIDDEN);
	}

	// Split: SPLIT TX and the frequency and mode of the other VFO / receiver on the scope;
	// duplex: DUP+ / DUP- TX and the receiver's frequency plus / minus the offset;
	// under the sub line while that shows
	{
		uint64_t txhz = 0;
		const bool sp = split_on() && other_freq(&txhz);
		const bool dp = !sp && dup_tx(&txhz);

		if (sp || dp) {
			const struct radio_mode *om = sp ? other_mode() : &G.st.rx[0].mode[0];	/* duplex: MAIN's */
			const int32_t lh = lv_font_get_line_height(G.f_med);
			char f[32];
			char line[128];

			fmt_freq(f, sizeof(f), txhz);
			snprintf(line, sizeof(line), "%s TX %s  %s%s", sp ? "SPLIT" : dup_dir() > 0 ? "DUP+" : "DUP-", f,
					om != NULL && om->valid ? om->name : "",
					om != NULL && om->data ? "-D" : "");
			set_text_if(G.l_txf, line);
			lv_obj_align(G.l_txf, LV_ALIGN_TOP_LEFT, U(4),
					U(2) + (lv_obj_has_flag(G.l_sub, LV_OBJ_FLAG_HIDDEN) ? 0 : lh + U(2)));
			lv_obj_remove_flag(G.l_txf, LV_OBJ_FLAG_HIDDEN);
		} else {
			lv_obj_add_flag(G.l_txf, LV_OBJ_FLAG_HIDDEN);
		}
	}

	// Squelch: SQL and its level in %, amber while set (rigs with the command)
	if (r != NULL && rigfile_cmd(r, "Squelch") != NULL && SQL_SHOWN()->valid) {
		snprintf(buf, sizeof(buf), SQL_SHOWN()->value ? "SQL %d" : "SQL OFF", (SQL_SHOWN()->value * 100 + 127) / 255);
		set_text_fixed(G.l_sql, buf);
		lv_obj_set_style_text_color(G.l_sql, lv_color_hex(SQL_SHOWN()->value ? C_AMBER : C_DIM), 0);
		lv_obj_remove_flag(G.l_sql, LV_OBJ_FLAG_HIDDEN);
	} else {
		lv_obj_add_flag(G.l_sql, LV_OBJ_FLAG_HIDDEN);
	}

	// RF power: PWR and its level in %, amber when low (under 10 %; rigs with the command)
	if (r != NULL && rigfile_cmd(r, "RF Power") != NULL && G.st.rf_power.valid) {
		const int pct = (G.st.rf_power.value * 100 + 127) / 255;	/* rounded: 254 is 100 % (2026-11-21: 99) */
		const double w = pwr_w(G.st.rf_power.value);	/* the watts on a second line */

		if (w >= 9.95)
			snprintf(buf, sizeof(buf), "PWR %d%%\n%.0f W", pct, w);
		else if (w >= 0.0)
			snprintf(buf, sizeof(buf), "PWR %d%%\n%.1f W", pct, w);
		else
			snprintf(buf, sizeof(buf), "PWR %d%%", pct);
		set_text_if(G.l_pwr, buf);
		lv_obj_set_style_text_color(G.l_pwr, lv_color_hex(pct < 10 ? C_AMBER : C_ACCENT), 0);
		lv_obj_remove_flag(G.l_pwr, LV_OBJ_FLAG_HIDDEN);
	} else {
		lv_obj_add_flag(G.l_pwr, LV_OBJ_FLAG_HIDDEN);
	}

	// Supply (addition 74, 2026-12-13): the rig's Vd, and Id where it has one (the
	// X6100 has none), as its own meter reads them: an IC-705 on a battery almost empty
	// dropped its WLAN
	{
		const struct radio_meter_value *vd = &G.st.meter[RADIO_METER_VD];
		const struct radio_meter_value *id = &G.st.meter[RADIO_METER_ID];

		if (vd->valid) {
			if (id->valid)
				snprintf(buf, sizeof(buf), "%.1f V\n%.1f A", vd->cal, id->cal);
			else
				snprintf(buf, sizeof(buf), "%.1f V", vd->cal);
			set_text_if(G.l_supply, buf);
			lv_obj_remove_flag(G.l_supply, LV_OBJ_FLAG_HIDDEN);
		} else {
			lv_obj_add_flag(G.l_supply, LV_OBJ_FLAG_HIDDEN);
		}
	}

	// Dual watch: DW dim while off, amber while on; only for a rig with two receivers
	// and the command. The other receiver (Icom 25 01 / 26 01: the unselected one, the
	// sub while main is selected) over the spectrum while it is on
	//
	// Step 2: rx[act_rx()] is Icom's selected receiver (the active one: tuning, mode and filter
	// go there), rx[1 - act_rx()] the other. The big frequency is the active one, tagged MAIN or
	// SUB; the line over the spectrum the other, a tap swaps. Shown while dual watch is
	// on, or while the sub is the active one (so the way back stays)
	//
	if (rig_has_dw() && G.st.dual_watch.valid) {
		const bool dw = G.st.dual_watch.value != 0;
		const bool on_sub = G.st.rx_selected.valid && G.st.rx_selected.value != 0;
		const struct radio_rx *other = &G.st.rx[1 - act_rx()];

		set_text_if(G.l_dw, "DW");
		lv_obj_set_style_text_color(G.l_dw, lv_color_hex(dw ? C_AMBER : C_DIM), 0);
		lv_obj_remove_flag(G.l_dw, LV_OBJ_FLAG_HIDDEN);

		if (dw || on_sub) {
			set_text_if(G.l_active, on_sub ? "SUB" : "MAIN");
			lv_obj_set_style_text_color(G.l_active, lv_color_hex(on_sub ? C_SUB : C_DIM), 0);
			lv_obj_remove_flag(G.l_active, LV_OBJ_FLAG_HIDDEN);
		} else {
			lv_obj_add_flag(G.l_active, LV_OBJ_FLAG_HIDDEN);
		}

		if ((dw || on_sub) && other->freq_valid[0]) {
			const bool keyed = (G.st.transmit.valid && G.st.transmit.value != 0) || G.info.ptt;
			uint64_t txhz = 0;
			char f[32];
			char line[128];

			// Addition 46: SUB selected and keyed with duplex: MAIN transmits, its TX
			// frequency on the MAIN line (the rig shows it there too)
			if (keyed && act_rx() == 1 && dup_tx(&txhz)) {
				fmt_freq(f, sizeof(f), txhz);
				snprintf(line, sizeof(line), "MAIN TX  %s  %s%s", f,
						other->mode[0].valid ? other->mode[0].name : "",
						other->mode[0].valid && other->mode[0].data ? "-D" : "");
			} else {
				fmt_freq(f, sizeof(f), other->freq_hz[0]);
				snprintf(line, sizeof(line), "%s  %s  %s%s", on_sub ? "MAIN" : "SUB", f,
						other->mode[0].valid ? other->mode[0].name : "",
						other->mode[0].valid && other->mode[0].data ? "-D" : "");
			}
			set_text_if(G.l_sub, line);
			lv_obj_remove_flag(G.l_sub, LV_OBJ_FLAG_HIDDEN);
		} else {
			lv_obj_add_flag(G.l_sub, LV_OBJ_FLAG_HIDDEN);
		}
	} else {
		lv_obj_add_flag(G.l_dw, LV_OBJ_FLAG_HIDDEN);
		lv_obj_add_flag(G.l_sub, LV_OBJ_FLAG_HIDDEN);
		lv_obj_add_flag(G.l_active, LV_OBJ_FLAG_HIDDEN);
	}
	vfo_text(buf, sizeof(buf));
	set_text_if(G.l_vfo, buf);
	// The rig name right after it, the time left of the latency: the full date and time
	// did not fit with the name in the centre (2026-11-18)
	lv_obj_align_to(G.l_model, G.l_vfo, LV_ALIGN_OUT_RIGHT_MID, U(12), 0);

	// UTC date and time (2026-11-18)
	{
		const time_t now = time(NULL);
		struct tm tm;

		if (gmtime_r(&now, &tm) != NULL) {
			snprintf(buf, sizeof(buf), "%04d%02d%02d %02d:%02d:%02dZ", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
					tm.tm_hour, tm.tm_min, tm.tm_sec);
			set_text_if(G.l_utc, buf);
		}
	}

	// Scope label
	if (rx->scope.mode.valid && rx->scope.span_hz.valid) {
		fmt_span(buf, sizeof(buf), rx->scope.mode.value, rx->scope.span_hz.value);
		set_text_if(G.l_scope_mode, buf);
	}

	// Bottom bar
	lv_obj_set_style_bg_color(G.b_lock, lv_color_hex(lock ? 0x8d6e1f : 0x263241), 0);
	if (G.muted)
		snprintf(buf, sizeof(buf), "%s", "MUTE");
	else
		snprintf(buf, sizeof(buf), "VOL %d", (G.volume * 100 + 127) / 255);
	lv_obj_set_style_bg_color(G.b_vol, lv_color_hex(G.muted ? 0x8d2f2f : 0x263241), 0);
	set_text_if(G.l_vol, buf);
	// PTT needs TX; the ATU button stays usable (in / out sends nothing on the air; its
	// tune checks TX itself)
	// Addition 86: not on WFM or the airband either (the rig cannot transmit there); a PTT
	// already held stays releasable
	if (!G.info.tx_available || (session_tx_inhibited(&G.st, NULL) && !G.info.ptt))
		lv_obj_add_state(G.b_ptt, LV_STATE_DISABLED);
	else
		lv_obj_remove_state(G.b_ptt, LV_STATE_DISABLED);

	// The rig's tuner: not known yet (ATU ?), out (ATU OFF, plain), in (ATU ON, green),
	// tuning (TUNING, amber)
	{
		const int tu = G.st.tuner.valid ? G.st.tuner.value : -1;

		lv_obj_set_style_bg_color(G.b_tune, lv_color_hex(tu == 2 ? 0x8d6e1f : tu == 1 ? 0x1f5d3a : 0x263241), 0);
		set_text_if(G.l_tune, tu == 2 ? "TUNING" : tu == 1 ? "ATU ON" : tu == 0 ? "ATU OFF" : "ATU ?");
		if (rig_no_tuner())
			lv_obj_add_flag(G.b_tune, LV_OBJ_FLAG_HIDDEN);
		else
			lv_obj_remove_flag(G.b_tune, LV_OBJ_FLAG_HIDDEN);
	}
	lv_obj_set_style_bg_color(G.b_ptt, lv_color_hex(G.info.ptt ? C_RED : 0x3a2328), 0);
	if (G.info.ptt && G.info.ptt_remaining_s > 0 && G.info.ptt_remaining_s <= 30) {
		snprintf(buf, sizeof(buf), "TX %d", G.info.ptt_remaining_s);
	} else if (G.info.ptt) {
		// The mic peak while keyed, after the mic gain (2026-11-15): held 0.5 s, so it
		// can be read; CLIP at full scale
		const uint32_t t = lv_tick_get();
		const double db = G.info.tx_peak > 1e-5f ? 20.0 * log10((double)G.info.tx_peak) : -99.0;

		if (db > G.tx_hold_db || (uint32_t)(t - G.tx_hold_t) >= 500u) {
			G.tx_hold_db = db;
			G.tx_hold_t = t;
		}
		if (G.tx_hold_db > -0.1)
			snprintf(buf, sizeof(buf), "%s", "TX CLIP");
		else
			snprintf(buf, sizeof(buf), "TX %d dB", (int)lround(G.tx_hold_db));
	} else if (G.info.tx_refused) {
		// The server gave TX to another client (wfserver: the first to connect; wfview
		// still connected, 2026-11-20): say so, not just a grey PTT
		snprintf(buf, sizeof(buf), "%s", "TX IN USE");
	} else if (session_tx_inhibited(&G.st, &why)) {
		snprintf(buf, sizeof(buf), "NO TX %s", why);	/* addition 86: WFM / AIRBAND */
	} else {
		snprintf(buf, sizeof(buf), "%s", "PTT");
	}
	set_text_if(G.l_ptt, buf);
}

static void update_overlay(void)
{
	char buf[160];
	const bool refused_all = G.info.state == SESSION_CONNECTED && G.st.refusing.valid && G.st.refusing.value == 2;

	if (G.info.state == SESSION_CONNECTED && G.st.rig_valid && !refused_all) {
		lv_obj_add_flag(G.overlay, LV_OBJ_FLAG_HIDDEN);
		G.power_on_sent = false;
		return;
	}

	// Connected, the rig's address known, no state: perhaps in standby; Power on offered.
	// Not while it refuses every command (Power on would be refused too)
	if (G.info.state == SESSION_CONNECTED && G.info.civ_addr != 0x00 && G.ops.power != NULL && !refused_all)
		lv_obj_remove_flag(G.b_power_on, LV_OBJ_FLAG_HIDDEN);
	else
		lv_obj_add_flag(G.b_power_on, LV_OBJ_FLAG_HIDDEN);

	// The CI-V address the rig gave at login: the ID query goes there (2026-11-17).
	// Addition 59 (2026-12-09): a rig refusing every command, the ID query too (an IC-9700
	// in DV gateway access point mode), says so rather than "rig off?"
	if (refused_all)
		snprintf(buf, sizeof(buf), "%s  CI-V 0x%02X\nrefuses all commands\n(DV gateway access point mode?)",
				G.st.rig_valid ? G.st.model : G.info.radio_name, G.info.civ_addr);
	else if (G.info.state == SESSION_CONNECTED)
		snprintf(buf, sizeof(buf), "%s  CI-V 0x%02X\n%s", G.info.radio_name, G.info.civ_addr,
				G.power_on_sent ? "switching on ..." : "reading radio state\n(rig off? Power on)");
	else if (G.info.status[0] != '\0')
		snprintf(buf, sizeof(buf), "%s\n%s", session_state_name(G.info.state), G.info.status);
	else
		snprintf(buf, sizeof(buf), "%s", session_state_name(G.info.state));
	set_text_if(G.l_overlay, buf);
	lv_obj_remove_flag(G.overlay, LV_OBJ_FLAG_HIDDEN);
}

//
// Scope markers (2026-11-18, as x6100_trx): red main / VFO A, green sub / VFO B, yellow
// TX while split, by identity as the IC-7851 (not by which is active). The active one
// always; the other while dual watch or split is on; TX (on the other one) with split.
// rx[0] is the selected receiver / VFO; the other is rx[1] (RX Frequency, two receivers)
// or rx[0]'s unselected (Unselected Freq: the other VFO, or the sub on the IC-9700)
//

#define C_MARK_M	0xE03030
#define C_MARK_S	0x3CC83C
#define C_MARK_T	0xF0D020

// The other receiver / VFO's frequency, false while not known. On a main / sub rig the
// second receiver only (RX Frequency); its Unselected Freq can be the other VFO of the
// same receiver (IC-9700), and S stood on M (2026-11-18). On an A / B rig the unselected
// VFO. With split, TX is there (the T marker, the TX line on the frequency box)
static bool other_freq(uint64_t *hz)
{
	if (rig_has_ms()) {
		if (!G.st.rx[1 - act_rx()].freq_valid[0])
			return false;
		*hz = G.st.rx[1 - act_rx()].freq_hz[0];
		return true;
	}
	if (!G.st.rx[act_rx()].freq_valid[1])
		return false;
	*hz = G.st.rx[act_rx()].freq_hz[1];
	return true;
}

// ... and its mode, NULL while not known
static const struct radio_mode *other_mode(void)
{
	const struct radio_mode *m = rig_has_ms() ? &G.st.rx[1 - act_rx()].mode[0] : &G.st.rx[act_rx()].mode[1];

	return m->valid ? m : NULL;
}

static void update_markers(void)
{
	struct ui_scope_marker mk[3];
	const bool ms = rig_has_ms();
	const bool second = ms ? G.st.rx_selected.valid && G.st.rx_selected.value != 0 : G.vfo_b[0];
	const bool split = split_on();
	const bool dw = G.st.dual_watch.valid && G.st.dual_watch.value != 0;
	const struct radio_rx *r0 = &G.st.rx[act_rx()];
	uint64_t other = 0;
	const bool other_ok = other_freq(&other);

	memset(mk, 0, sizeof(mk));
	// [0] main / A, [1] sub / B, [2] TX
	mk[0].color = C_MARK_M;
	mk[1].color = C_MARK_S;
	mk[2].color = C_MARK_T;
	mk[0].tag = ms ? 'M' : 'A';
	mk[1].tag = ms ? 'S' : 'B';
	mk[2].tag = 'T';

	// The active one, and the other where it is known and wanted
	mk[second ? 1 : 0].on = true;
	mk[second ? 1 : 0].hz = r0->freq_hz[0];
	// The other one whenever it is known, T always: on the other one with split, else on
	// the active one (2026-11-18: with DW / split only, S and T were hardly ever seen)
	(void)dw;
	if (other_ok) {
		mk[second ? 0 : 1].on = true;
		mk[second ? 0 : 1].hz = other;
	}
	mk[2].on = true;
	{
		uint64_t dhz = 0;

		mk[2].hz = other_ok && split ? other : dup_tx(&dhz) ? dhz : r0->freq_hz[0];
	}
	ui_scope_set_markers(&G.scope, mk);
}

//
// A new session for the same screen (the app's reconnect after a lost link, 2026-11-18):
// the ops stay, their context changes. What the old session held for the screen is set
// again (mute) or starts over (the audio route is sent again, the audio watch)
//

void ui_set_ctx(void *ctx)
{
	G.ops.ctx = ctx;
	G.last_mode = -1;	/* the new session begins at 100 Hz: the step kept again (2026-11-22) */
	G.route_sent = AUDIO_ROUTE_AUTO;	/* the new session starts there; the choice stays and is sent again */
	G.power_on_sent = false;
	G.aud_t = 0;
	if (G.muted)
		set_mute(true);
	else
		G.ops.set_volume(G.ops.ctx, G.volume);
}

void ui_poll(void)
{
	G.ops.get_info(G.ops.ctx, &G.info);
	G.ops.get_state(G.ops.ctx, &G.st);
	route_follow();

	// Keep a held PTT alive; drop it when the session no longer keys
	if (G.ptt_held) {
		if (!G.info.ptt && G.info.tx_notices != 0 && G.info.state != SESSION_CONNECTED)
			G.ptt_held = false;
		else
			G.ops.ptt_heartbeat(G.ops.ctx);
	}

	if (G.ops.get_scope_row(G.ops.ctx, &G.row) && (!G.have_row || G.row.seq != G.row_seq)) {
		G.have_row = true;
		G.row_seq = G.row.seq;
		ui_scope_push(&G.scope, &G.row, G.st.amp_max > 0 ? G.st.amp_max : 160);
	}

	if (G.st.rx[act_rx()].freq_valid[0] && G.st.rx[act_rx()].mode[0].valid) {
		const struct radio_mode *m = &G.st.rx[act_rx()].mode[0];

		// CENTER (Scope Mode 0): the rows follow a tap at once, as on the rig (2026-12-19)
		ui_scope_set_centre(&G.scope, G.st.rx[act_rx()].scope.mode.valid && G.st.rx[act_rx()].scope.mode.value == 0);
		ui_scope_set_passband(&G.scope, G.st.rx[act_rx()].freq_hz[0], m->name,
				fw_shown()->valid ? fw_shown()->value : 0);
		update_markers();
	}

	atu_poll();
	rxsel_poll();
	band_wait_check();
	regs_wait_check();
	update_lines();
	agc_row_fit();	/* the AGC row's font: its visible tags fit (2026-12-17) */
	update_meter();
	update_overlay();
	dv_learn();	/* D-STAR: the routes used, 2026-12-10 */
	dva_step();	/* an access repeater picked: its frequency, shift and R1 after the rig left DR */
	update_dvrx();	/* D-STAR: what is received, 2026-12-11 */
	update_dvcard();	/* D-STAR: the caller card, 2026-12-16 */
	update_fdv();	/* FreeDV RADE: its lines over the spectrum, 2026-12-24 */
	update_c4fm();	/* C4FM: the same, 2027-01-02 */
}
