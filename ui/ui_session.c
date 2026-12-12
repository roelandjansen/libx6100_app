// SPDX-License-Identifier: GPL-3.0-or-later
//
// struct ui_ops on top of a session (receiver 0, selected VFO)
//

#include "ui/ui.h"

#include "core/rig.h"
#include "core/rigfile.h"

static void op_get_state(void *ctx, struct radio_state *out)
{
	session_get_state(ctx, out);
}

static void op_get_info(void *ctx, struct session_info *out)
{
	session_get_info(ctx, out);
}

// The newest scope row of either receiver (2026-11-15): the rig sends the sub's once
// its scope is switched to the sub (Scope Main/Sub), the rows carry the receiver
static bool op_get_scope_row(void *ctx, struct radio_scope_row *out)
{
	struct radio_scope_row sub;
	struct radio_state st;
	bool have_main;

	// Dual scope on (both receivers' rows come, e.g. left so by wfba2 with two scope
	// windows): the selected receiver's only; the app showed MAIN's and SUB's in turn on
	// an IC-785x (2026-12-05)
	session_get_state(ctx, &st);
	if (st.scope_dual.valid && st.scope_dual.value != 0)
		return session_get_scope_row(ctx, st.rx_selected.valid && st.rx_selected.value != 0 ? 1 : 0, out);

	have_main = session_get_scope_row(ctx, 0, out);

	if (session_get_scope_row(ctx, 1, &sub) && (!have_main || sub.seq > out->seq)) {
		*out = sub;
		return true;
	}
	return have_main;
}

static const struct rig_def *op_get_rig(void *ctx)
{
	return session_rig_def(ctx);
}

// The selected receiver's rx[] slot: 1 with SUB selected where the core keeps MAIN in
// rx[0] and SUB in rx[1] whichever is selected (Command29 rigs, addition 34; the IC-9700,
// addition 35), else 0. The app showed and tuned MAIN with SUB selected (2026-12-02)
static uint8_t sel_slot(void *ctx)
{
	struct radio_state st;

	session_get_state(ctx, &st);
	return st.rx_absolute && st.rx_selected.valid && st.rx_selected.value == 1 ? 1 : 0;
}

static int op_set_freq(void *ctx, uint64_t hz)
{
	const uint8_t i = sel_slot(ctx);

	return i != 0 ? session_set_rx_freq(ctx, i, hz) : session_set_freq(ctx, 0, hz);
}

// Addition 45 (2026-12-03): on a band group rig (IC-9700) tuning past a band edge comes
// round from the band's other edge, as the rig does (2 m: 144 - 148 - 144); the target
// is then set as a frequency. 0 when the step stays within the band (or no band group)
static uint64_t tune_wrapped(void *ctx, uint8_t i, int steps)
{
	const struct rig_def *def = session_rig_def(ctx);
	struct radio_state st;
	uint64_t lo = 0;
	uint64_t hi = 0;
	uint64_t cur;
	uint64_t target;
	int64_t off;

	session_get_state(ctx, &st);
	if (def == NULL || !st.rx[i].freq_valid[0])
		return 0;
	cur = st.rx[i].freq_hz[0];
	if (!rigfile_band_span(def, cur, &lo, &hi) || hi <= lo)
		return 0;
	target = rig_round_frequency(cur, steps, session_get_step(ctx));
	if (target >= lo && target <= hi)
		return 0;
	off = ((int64_t)target - (int64_t)lo) % (int64_t)(hi - lo);
	if (off < 0)
		off += (int64_t)(hi - lo);
	return lo + (uint64_t)off;
}

static int op_tune(void *ctx, int steps)
{
	const uint8_t i = sel_slot(ctx);
	const uint64_t w = tune_wrapped(ctx, i, steps);

	if (w != 0)
		return i != 0 ? session_set_rx_freq(ctx, i, w) : session_set_freq(ctx, 0, w);
	return i != 0 ? session_tune_rx(ctx, i, steps) : session_tune(ctx, 0, steps);
}

static int op_set_mode(void *ctx, int mode_num, int data, int filter)
{
	return session_set_mode(ctx, sel_slot(ctx), mode_num, data, filter);
}

// A setting goes to the selected receiver (2026-12-06): the IC-9700 has no receiver byte
// and the core selects the receiver a setting is for first (addition 50), so receiver 0
// with SUB selected put MAIN back on the rig. Rigs without the byte ignore it
static int op_set_value(void *ctx, const char *type, int value)
{
	return session_set_value(ctx, type, sel_slot(ctx), value);
}

// The other VFO's / receiver's frequency (split TX, 2026-12-06): on a two-receiver rig
// the receiver not selected, else VFO B (the unselected VFO)
static int op_set_other_freq(void *ctx, uint64_t hz)
{
	struct radio_state st;

	session_get_state(ctx, &st);
	if (st.receivers > 1 && st.rx_absolute)
		return session_set_rx_freq(ctx, (uint8_t)(1 - sel_slot(ctx)), hz);
	return session_set_freq(ctx, 1, hz);
}

static int op_set_span(void *ctx, uint32_t half_span_hz)
{
	return session_set_span(ctx, 0, half_span_hz);
}

static void op_set_step(void *ctx, uint32_t hz)
{
	session_set_step(ctx, hz);
}

static uint32_t op_get_step(void *ctx)
{
	return session_get_step(ctx);
}

static void op_set_lock(void *ctx, bool locked)
{
	session_set_freq_lock(ctx, locked);
}

static bool op_get_lock(void *ctx)
{
	return session_get_freq_lock(ctx);
}

static void op_set_rx_gain(void *ctx, unsigned int pct)
{
	session_set_rx_gain(ctx, pct);
}

static void op_set_volume(void *ctx, uint8_t volume)
{
	session_set_volume(ctx, volume);
}

static int op_ptt(void *ctx, int on)
{
	return tx_ptt(ctx, on);
}

static int op_ptt_heartbeat(void *ctx)
{
	return tx_ptt_heartbeat(ctx);
}

static int op_atu_tune(void *ctx)
{
	return tx_tune(ctx);
}

static int op_get_value(void *ctx, const char *type)
{
	return session_get_value(ctx, type, 0);
}

static int op_set_value_rx(void *ctx, const char *type, int rx, int value)
{
	return rx < 0 || rx > 255 ? -1 : session_set_value(ctx, type, (uint8_t)rx, value);
}

static int op_get_value_rx(void *ctx, const char *type, int rx)
{
	return rx < 0 || rx > 255 ? -1 : session_get_value(ctx, type, (uint8_t)rx);
}

// The rig on / off (session_power: with the FE run for power on, as wfview)
static int op_power(void *ctx, int on)
{
	return session_power(ctx, on);
}

static void op_test_tone(void *ctx, int on)
{
	tx_set_test_tone(ctx, on);
}

static void op_audio_route(void *ctx, int route)
{
	session_set_audio_route(ctx, route);
}

static void op_tx_mute(void *ctx, int on)
{
	tx_set_mic_mute(ctx, on);
}

static int op_send_cmd(void *ctx, const char *type)
{
	return session_send_cmd(ctx, type);
}

static int op_read_band_stack(void *ctx, int bsr)
{
	return session_read_band_stack(ctx, bsr);
}

static bool op_get_band_stack(void *ctx, struct radio_band_stack *out, uint32_t *seq)
{
	*seq = session_band_stack_seq(ctx);
	return session_get_band_stack(ctx, out);
}

static int op_set_dv_tx(void *ctx, const char *ur, const char *r1, const char *r2)
{
	return session_set_dv_tx(ctx, ur, r1, r2);
}

static int op_band_stack_apply(void *ctx, const struct radio_band_stack *b)
{
	return session_band_stack_apply(ctx, sel_slot(ctx), b);
}

static int op_read_band_stack_reg(void *ctx, int bsr, int reg)
{
	return session_read_band_stack_reg(ctx, bsr, reg);
}

static uint32_t op_get_band_stack_regs(void *ctx, struct radio_band_stack out[3])
{
	return session_get_band_stack_regs(ctx, out);
}

void ui_ops_from_session(struct ui_ops *ops, struct session *s)
{
	ops->ctx = s;
	ops->get_state = op_get_state;
	ops->get_info = op_get_info;
	ops->get_scope_row = op_get_scope_row;
	ops->get_rig = op_get_rig;
	ops->set_freq = op_set_freq;
	ops->tune = op_tune;
	ops->set_mode = op_set_mode;
	ops->set_value = op_set_value;
	ops->set_other_freq = op_set_other_freq;
	ops->get_value = op_get_value;
	ops->set_value_rx = op_set_value_rx;
	ops->get_value_rx = op_get_value_rx;
	ops->power = op_power;
	ops->test_tone = op_test_tone;
	ops->audio_route = op_audio_route;
	ops->tx_mute = op_tx_mute;
	ops->send_cmd = op_send_cmd;
	ops->set_span = op_set_span;
	ops->set_step = op_set_step;
	ops->get_step = op_get_step;
	ops->set_lock = op_set_lock;
	ops->get_lock = op_get_lock;
	ops->set_volume = op_set_volume;
	ops->set_rx_gain = op_set_rx_gain;
	ops->ptt = op_ptt;
	ops->ptt_heartbeat = op_ptt_heartbeat;
	ops->atu_tune = op_atu_tune;
	ops->read_band_stack = op_read_band_stack;
	ops->get_band_stack = op_get_band_stack;
	ops->read_band_stack_reg = op_read_band_stack_reg;
	ops->band_stack_apply = op_band_stack_apply;
	ops->set_dv_tx = op_set_dv_tx;
	ops->get_band_stack_regs = op_get_band_stack_regs;
}
