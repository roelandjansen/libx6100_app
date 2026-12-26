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

enum rig_step {
	RIG_OFF,
	RIG_TAKE,		/* USB-D asked, not shown yet */
	RIG_SETTLE,		/* shown; the roofing filter being read */
	RIG_ON,
	RIG_REFUSED,		/* USB-D never came */
	RIG_LEFT,		/* another mode by hand: only the roofing filter is looked at */
	RIG_BACK,		/* the old mode asked, not shown yet */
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

	//
	// As last seen
	//
	int roof;
	int filter;
	int width;		/* Hz, 0 not known */
	int64_t roof_ms;	/* when set here: 1.2 kHz until the rig has answered */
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

static bool is_usbd(const struct radio_mode *m)
{
	return strcmp(m->name, "USB") == 0 && m->data != 0;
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

static void put_back(bool at_end, int64_t now_ms)
{
	char t[64];

	roof_back(at_end);
	G.host.set_mode(G.slot, G.old.num, G.old.data, G.old.filter, at_end);
	snprintf(t, sizeof(t), "FreeDV: back to %.12s%s FIL%d", G.old.name, G.old.data != 0 ? "-D" : "", G.old.filter);
	say(t);
	step_to(RIG_BACK, now_ms);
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

void fdv_rig_pass(const struct fdv_rig_in *in)
{
	const struct radio_rx *r;
	const struct radio_mode *m;
	const struct fdv_status *fs = in->fdv;
	bool want;

	G.up = in->up;
	if (G.step != RIG_OFF && strcmp(G.rig, G.key) != 0)
		G.step = RIG_OFF;	/* another rig: what was there is not its */
	if (!fs->running)
		G.armed = false;
	if (!in->up) {
		// Not set yet: the next connect does not do it. Set: held until the link is back
		if (G.step == RIG_OFF || G.step == RIG_BACK) {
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
		if (!want)
			return;
		G.rx = fs->rx == 1 ? 1 : 0;
	} else if (G.rx != (fs->rx == 1 ? 1 : 0)) {
		want = false;		/* the other receiver: this one back first */
	}
	G.slot = in->slot[G.rx];
	if (G.slot < 0 || G.slot >= RADIO_MAX_RX)
		return;
	r = &in->st->rx[G.slot];
	m = &r->mode[0];
	if (!m->valid)
		return;
	G.filter = m->filter;
	G.width = r->filter_width.valid ? r->filter_width.value :
		in->st->receivers < 2 && in->st->filter_width.valid ? in->st->filter_width.value : 0;
	if (G.roof_ms == 0 || in->now_ms - G.roof_ms >= C_SETTLE_MS) {
		G.roof = r->roofing.valid ? r->roofing.value : -1;
		G.roof_ms = 0;
	}

	switch (G.step) {
	case RIG_OFF: {
		const int num = usb_num(in->def);

		if (num < 0 || in->def->n_filters < FDV_RIG_FILTER || strcmp(m->name, "DV") == 0) {
			G.armed = false;
			return;
		}
		snprintf(G.rig, sizeof(G.rig), "%s", G.key);
		G.old = *m;
		G.old_roof = -1;
		if (!is_usbd(m) || m->filter != FDV_RIG_FILTER)
			G.host.set_mode(G.slot, num, 1, FDV_RIG_FILTER, false);
		say("FreeDV: the rig to USB-D FIL2 for RADE V2");
		step_to(RIG_TAKE, in->now_ms);
		return;
	}
	case RIG_TAKE:
		if (!want)
			put_back(false, in->now_ms);
		else if (is_usbd(m) && m->filter == FDV_RIG_FILTER)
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
		if (!is_usbd(m)) {
			say("FreeDV: another mode chosen, it stays");
			G.armed = false;
			step_to(RIG_LEFT, in->now_ms);
		} else if (!want) {
			put_back(false, in->now_ms);
		} else if (G.step == RIG_SETTLE && in->now_ms - G.since_ms >= C_SETTLE_MS) {
			if (has_1k2(in->def) && G.roof >= 0) {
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
	case RIG_LEFT:
		// The roofing filter as the new mode has it: 1.2 kHz still there is ours
		if (in->now_ms - G.since_ms >= C_SETTLE_MS) {
			roof_back(false);
			step_to(RIG_OFF, in->now_ms);
		}
		return;
	case RIG_BACK:
		// Not before the rig shows the old mode: a new press would take USB-D for the old one
		if ((m->num == G.old.num && m->data == G.old.data && m->filter == G.old.filter) ||
				in->now_ms - G.since_ms >= C_BACK_MS)
			step_to(RIG_OFF, in->now_ms);
		return;
	}
}

void fdv_rig_end(void)
{
	if (!G.up)
		return;		/* the link is gone: held for the same rig */
	if (G.step == RIG_LEFT)
		roof_back(true);
	else if (G.step != RIG_OFF)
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
