// SPDX-License-Identifier: GPL-3.0-or-later
//
// The rig set for RADE V2: USB-D, FIL2, roofing. See fdv_rig.h.
//

#include "core/fdv_rig.h"

#include <stdio.h>
#include <string.h>

#define C_TAKE_MS	3000	/* USB-D shown by the rig within this, or not taken */
#define C_SETTLE_MS	1000	/* after a mode change: the new filter's width and roofing are read */
#define C_BACK_MS	3000	/* the old mode shown again within this */

#define C_LEFT_N	16	/* bands left in USB-D */

enum rig_step {
	RIG_OFF,
	RIG_TAKE,		/* USB-D asked, not shown yet */
	RIG_SETTLE,		/* shown; the roofing filter being read */
	RIG_ON,
	RIG_REFUSED,		/* USB-D never came */
	RIG_MOVED,		/* another band or mode: looked at once it has settled */
	RIG_PARKED,		/* a band on FM, AM, DV: left so, the next band looked at again */
	RIG_BACK,		/* the old mode asked, not shown yet */
};

//
// A band left while RADE had it in USB-D: the rig and the clients bring it back so
//

struct left_band {
	int rx;
	int band;
	uint64_t hz;
	struct radio_mode old;
};

static struct {
	struct fdv_rig_host host;
	bool enabled;
	bool armed;		/* pressed, not only restored */
	bool up;
	char key[80];

	//
	// What was there
	//
	enum rig_step step;
	int64_t since_ms;
	char rig[80];		/* the key it is of */
	int rx;			/* MAIN 0, SUB 1 */
	int slot;
	struct radio_mode old;
	int old_roof;		/* -1 not read or none */
	int band;		/* the rig file's band the rig was set on, -1 outside them */
	uint64_t hz;		/* the last frequency on it */
	bool parked;		/* that band was left as it is */
	size_t left_n;
	struct left_band left[C_LEFT_N];
	int64_t left_ms;	/* back on one of them since; 0 not */

	//
	// As last seen
	//
	struct radio_mode now;
	int now_band;
	uint64_t now_hz;
	int roof;
	int64_t roof_ms;	/* when set here: 1.2 kHz until the rig has answered */
	int filter;
	int width;		/* Hz, 0 not known */
} G;

static void say(const char *msg)
{
	if (G.host.log != NULL)
		G.host.log(msg);
}

static void step_to(enum rig_step s, int64_t now_ms)
{
	G.step = s;
	G.since_ms = now_ms;
}

//
// The rig file's part
//

static int usb_num(const struct rig_def *def)
{
	for (size_t i = 0; i < def->n_modes; i++)
		if (strcmp(def->modes[i].name, "USB") == 0)
			return def->modes[i].num;
	return -1;
}

static bool has_1k2(const struct rig_def *def)
{
	const struct rig_cmd *c = rigfile_cmd(def, "Roofing Filter");

	return c != NULL && c->get && c->set && c->max >= FDV_RIG_ROOFING_1K2;
}

static int band_at(const struct rig_def *def, uint64_t hz)
{
	for (size_t i = 0; i < def->n_bands && i < RIG_MAX_BANDS; i++)
		if (hz >= def->bands[i].start && hz <= def->bands[i].end)
			return (int)i;
	return -1;
}

//
// Modes
//

static bool is_usbd(const struct radio_mode *m)
{
	return strcmp(m->name, "USB") == 0 && m->data != 0;
}

static bool is_set(const struct radio_mode *m)
{
	return is_usbd(m) && m->filter == FDV_RIG_FILTER;
}

static bool same_mode(const struct radio_mode *a, const struct radio_mode *b)
{
	return a->num == b->num && a->data == b->data && a->filter == b->filter;
}

// A band that comes up in one of these goes to USB-D; FM, AM or DV there is a channel
static bool is_narrow(const struct radio_mode *m)
{
	static const char *const C_NAMES[] = { "USB", "LSB", "CW", "CW-R", "RTTY", "RTTY-R", "PSK", "PSK-R" };

	for (size_t i = 0; i < sizeof(C_NAMES) / sizeof(C_NAMES[0]); i++)
		if (strcmp(m->name, C_NAMES[i]) == 0)
			return true;
	return false;
}

//
// The bands left in USB-D
//

static void left_drop(size_t i)
{
	G.left_n--;
	memmove(&G.left[i], &G.left[i + 1], (G.left_n - i) * sizeof(G.left[0]));
}

static int left_find(int rx, int band)
{
	for (size_t i = 0; i < G.left_n; i++)
		if (G.left[i].rx == rx && G.left[i].band == band)
			return (int)i;
	return -1;
}

static void left_add(void)
{
	const int at = left_find(G.rx, G.band);

	if (at >= 0)
		left_drop((size_t)at);
	if (G.left_n == C_LEFT_N)
		left_drop(0);
	G.left[G.left_n++] = (struct left_band){ G.rx, G.band, G.hz, G.old };
}

// What the band now on goes back to: what it had before RADE where it comes up as RADE left
// it, the mode it came up in, or (carry: tuned there in USB-D) the one of the band before
static void adopt(bool carry)
{
	const int at = left_find(G.rx, G.now_band);
	const bool as_left = at >= 0 && is_usbd(&G.now) && G.left[at].hz == G.now_hz;

	if (as_left)
		G.old = G.left[at].old;
	else if (!carry)
		G.old = G.now;
	if (at >= 0)
		left_drop((size_t)at);
	G.band = G.now_band;
	G.hz = G.now_hz;
}

// Another band than the one set: that one noted, this one's old mode taken
static void band_moved(void)
{
	const bool carry = !G.parked && is_usbd(&G.now) && G.now.filter == G.filter;

	if (!G.parked)
		left_add();
	G.parked = false;
	adopt(carry);
}

//
// Back to what was there: the roofing filter first, while its FIL is still the one it was
// read with (a rig may keep one for each FIL), and only if it is still the 1.2 kHz set here
//

static void roof_back(bool at_end)
{
	if (G.old_roof >= 0 && G.old_roof != FDV_RIG_ROOFING_1K2 && G.roof == FDV_RIG_ROOFING_1K2)
		G.host.set_value(G.slot, "Roofing Filter", G.old_roof, at_end);
	G.old_roof = -1;
	G.roof_ms = 0;
}

static void say_back(const struct radio_mode *m)
{
	char t[64];

	snprintf(t, sizeof(t), "FreeDV: back to %.12s%s FIL%d", m->name, m->data != 0 ? "-D" : "", m->filter);
	say(t);
}

static void put_back(bool at_end, int64_t now_ms)
{
	roof_back(at_end);
	G.host.set_mode(G.slot, G.old.num, G.old.data, G.old.filter, at_end);
	say_back(&G.old);
	step_to(RIG_BACK, now_ms);
}

// RECEIVE off and back on a band RADE left in USB-D: its own mode again, once it has settled
static void left_look(const struct fdv_rig_in *in)
{
	for (size_t i = 0; i < G.left_n; i++) {
		const struct left_band l = G.left[i];
		const struct radio_rx *r;
		const struct radio_mode *m;

		if (in->slot[l.rx] < 0 || in->slot[l.rx] >= RADIO_MAX_RX)
			continue;
		r = &in->st->rx[in->slot[l.rx]];
		m = &r->mode[0];
		if (!r->freq_valid[0] || !m->valid || band_at(in->def, r->freq_hz[0]) != l.band)
			continue;
		if (G.left_ms == 0)
			G.left_ms = in->now_ms;
		if (in->now_ms - G.left_ms < C_SETTLE_MS)
			return;
		G.left_ms = 0;
		left_drop(i);
		if (is_set(m) && r->freq_hz[0] == l.hz) {
			G.host.set_mode(in->slot[l.rx], l.old.num, l.old.data, l.old.filter, false);
			say_back(&l.old);
		}
		return;
	}
	G.left_ms = 0;
}

//
// Public
//

void fdv_rig_init(const struct fdv_rig_host *host)
{
	memset(&G, 0, sizeof(G));
	G.host = *host;
	G.old_roof = -1;
}

void fdv_rig_set_key(const char *key)
{
	snprintf(G.key, sizeof(G.key), "%s", key);
}

void fdv_rig_enable(bool on)
{
	G.enabled = on;
}

bool fdv_rig_enabled(void)
{
	return G.enabled;
}

void fdv_rig_press(void)
{
	G.armed = true;
}

// USB-D with FIL2 asked, where it is not so already
static void take(const struct fdv_rig_in *in)
{
	if (!is_set(&G.now))
		G.host.set_mode(G.slot, usb_num(in->def), 1, FDV_RIG_FILTER, false);
	step_to(RIG_TAKE, in->now_ms);
}

// Another band or mode, settled
static void moved(const struct fdv_rig_in *in, bool want)
{
	if (G.now_band != G.band) {
		band_moved();
		if (!want && is_usbd(&G.now)) {
			put_back(false, in->now_ms);
		} else if (!want) {
			roof_back(false);
			step_to(RIG_OFF, in->now_ms);
		} else if (is_narrow(&G.now)) {
			say("FreeDV: another band, USB-D FIL2 there too");
			take(in);
		} else {
			roof_back(false);
			G.parked = true;
			step_to(RIG_PARKED, in->now_ms);
		}
	} else if (is_usbd(&G.now)) {
		step_to(RIG_SETTLE, in->now_ms);
	} else {
		say("FreeDV: another mode chosen, it stays");
		G.armed = false;
		roof_back(false);	/* as the new mode has it: 1.2 kHz still there is ours */
		step_to(RIG_OFF, in->now_ms);
	}
}

void fdv_rig_pass(const struct fdv_rig_in *in)
{
	const struct radio_rx *r;
	const struct fdv_status *fs = in->fdv;
	bool want;
	bool changed;

	G.up = in->up;
	if (strcmp(G.rig, G.key) != 0) {
		G.step = RIG_OFF;	/* another rig: what was there is not its */
		G.left_n = 0;
		snprintf(G.rig, sizeof(G.rig), "%s", G.key);
	}
	if (!fs->running)
		G.armed = false;
	if (!in->up) {
		// Not set yet: the next connect does not do it. Set: held until the link is back
		if (G.step == RIG_OFF || G.step == RIG_BACK || G.step == RIG_PARKED) {
			G.step = RIG_OFF;
			G.armed = false;
		}
		G.since_ms = in->now_ms;
		return;
	}
	// Never while transmitting; the end of over is still going when RECEIVE stops
	if (in->def == NULL || fs->tx || (in->st->transmit.valid && in->st->transmit.value != 0))
		return;

	want = G.armed && G.enabled && fs->running && fs->v2;
	if (G.step == RIG_OFF) {
		if (!want) {
			left_look(in);
			return;
		}
		G.rx = fs->rx == 1 ? 1 : 0;
	} else if (G.rx != (fs->rx == 1 ? 1 : 0)) {
		want = false;		/* the other receiver: this one back first */
	}
	G.slot = in->slot[G.rx];
	if (G.slot < 0 || G.slot >= RADIO_MAX_RX)
		return;
	r = &in->st->rx[G.slot];
	if (!r->mode[0].valid || !r->freq_valid[0])
		return;
	changed = !same_mode(&G.now, &r->mode[0]) || G.now_band != band_at(in->def, r->freq_hz[0]);
	G.now = r->mode[0];
	G.now_hz = r->freq_hz[0];
	G.now_band = band_at(in->def, G.now_hz);
	G.width = r->filter_width.valid ? r->filter_width.value :
		in->st->receivers < 2 && in->st->filter_width.valid ? in->st->filter_width.value : 0;
	if (G.roof_ms == 0 || in->now_ms - G.roof_ms >= C_SETTLE_MS) {
		G.roof = r->roofing.valid ? r->roofing.value : -1;
		G.roof_ms = 0;
	}

	// Another band, or out of USB-D: the frequency and the mode come one after the other
	if ((G.step == RIG_TAKE || G.step == RIG_REFUSED || G.step == RIG_SETTLE || G.step == RIG_ON ||
			G.step == RIG_PARKED) && (G.now_band != G.band ||
			((G.step == RIG_SETTLE || G.step == RIG_ON) && !is_usbd(&G.now)))) {
		step_to(RIG_MOVED, in->now_ms);
		return;
	}
	if (G.step != RIG_MOVED && G.step != RIG_BACK) {
		G.hz = G.now_hz;
		G.filter = G.now.filter;
	}

	switch (G.step) {
	case RIG_OFF:
		if (usb_num(in->def) < 0 || in->def->n_filters < FDV_RIG_FILTER || strcmp(G.now.name, "DV") == 0) {
			G.armed = false;
			return;
		}
		G.old_roof = -1;
		G.parked = false;
		adopt(false);
		say("FreeDV: the rig to USB-D FIL2 for RADE V2");
		take(in);
		return;
	case RIG_TAKE:
		if (!want)
			put_back(false, in->now_ms);
		else if (is_set(&G.now))
			step_to(RIG_SETTLE, in->now_ms);
		else if (in->now_ms - G.since_ms >= C_TAKE_MS) {
			say("FreeDV: the rig did not take USB-D FIL2");
			step_to(RIG_REFUSED, in->now_ms);
		}
		return;
	case RIG_REFUSED:
		if (!want)
			put_back(false, in->now_ms);
		return;
	case RIG_SETTLE:
	case RIG_ON:
		if (!want) {
			put_back(false, in->now_ms);
		} else if (G.step == RIG_SETTLE && in->now_ms - G.since_ms >= C_SETTLE_MS) {
			// On the next band it may be 1.2 kHz from here still: the first one stays noted
			if (has_1k2(in->def) && G.roof >= 0) {
				if (G.old_roof < 0 || G.roof != FDV_RIG_ROOFING_1K2)
					G.old_roof = G.roof;
				if (G.roof != FDV_RIG_ROOFING_1K2) {
					G.host.set_value(G.slot, "Roofing Filter", FDV_RIG_ROOFING_1K2, false);
					G.roof = FDV_RIG_ROOFING_1K2;
					G.roof_ms = in->now_ms;
				}
			}
			step_to(RIG_ON, in->now_ms);
		}
		return;
	case RIG_MOVED:
		if (changed)
			G.since_ms = in->now_ms;	/* still moving: bands stepped through */
		else if (in->now_ms - G.since_ms >= C_SETTLE_MS)
			moved(in, want);
		return;
	case RIG_PARKED:
		if (!want)
			step_to(RIG_OFF, in->now_ms);
		return;
	case RIG_BACK:
		// Not before the rig shows the old mode: a new press would take USB-D for the old one
		if (same_mode(&G.now, &G.old) || in->now_ms - G.since_ms >= C_BACK_MS)
			step_to(RIG_OFF, in->now_ms);
		return;
	}
}

void fdv_rig_end(void)
{
	if (!G.up)
		return;		/* the link is gone: held for the same rig */
	if (G.step == RIG_MOVED && G.now_band != G.band)
		band_moved();
	if (G.step == RIG_MOVED && !is_usbd(&G.now))
		roof_back(true);
	else if (G.step != RIG_OFF && G.step != RIG_PARKED)
		put_back(true, 0);
	G.step = RIG_OFF;
	G.armed = false;
	G.up = false;
}

bool fdv_rig_text(char *out, size_t n)
{
	out[0] = '\0';
	if (!G.up || !G.armed)
		return false;
	if (G.step == RIG_REFUSED) {
		snprintf(out, n, "USB-D FIL%d not taken", FDV_RIG_FILTER);
		return true;
	}
	if (G.step != RIG_ON)
		return false;
	if (G.width != 0 && (G.width < FDV_RIG_MIN_HZ || G.width > FDV_RIG_MAX_HZ)) {
		snprintf(out, n, "FIL%d is %d Hz, set 1.2k", G.filter, G.width);
		return true;
	}
	if (G.width != 0)
		snprintf(out, n, "USB-D FIL%d %d Hz%s", G.filter, G.width,
			G.roof == FDV_RIG_ROOFING_1K2 ? ", roofing 1.2 kHz" : "");
	else
		snprintf(out, n, "USB-D FIL%d", G.filter);
	return false;
}
