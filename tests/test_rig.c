// SPDX-License-Identifier: GPL-3.0-or-later
//
// Host test: rig file reader on the real X6100.rig, model detection,
// queue scheduling, CI-V decoding (frequency, mode, meter) and scope rows.
// Run from the repository root (reads rigs/).
//

#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>

#include "core/rig.h"
#include "core/rigfile.h"

static int G_FAILS;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
		G_FAILS++; \
	} \
} while (0)

#define C_MAX_OUT 512

static struct {
	size_t n;
	size_t len[C_MAX_OUT];
	uint8_t f[C_MAX_OUT][160];	/* a memory record: 1A 00 and up to RADIO_MEM_RAW */
	uint32_t groups;
	char err[256];
} G;

static struct rig G_RIG;
static struct rig_def G_DEF;

static int ev_send(void *ctx, const uint8_t *civ, size_t len)
{
	(void)ctx;
	if (G.n < C_MAX_OUT && len <= sizeof(G.f[0])) {
		memcpy(G.f[G.n], civ, len);
		G.len[G.n] = len;
	}
	G.n++;
	return 0;
}

static void ev_changed(void *ctx, uint32_t groups)
{
	(void)ctx;
	G.groups |= groups;
}

static void ev_error(void *ctx, const char *msg)
{
	(void)ctx;
	snprintf(G.err, sizeof(G.err), "%s", msg);
}

static const struct rig_events C_EV = { ev_send, ev_changed, ev_error, NULL };

static int sent(const uint8_t *frame, size_t len)
{
	size_t i;

	for (i = 0; i < G.n && i < C_MAX_OUT; i++) {
		if (G.len[i] == len && memcmp(G.f[i], frame, len) == 0)
			return 1;
	}
	return 0;
}

static void feed(const uint8_t *f, size_t len)
{
	rig_input(&G_RIG, f, len, 1000);
}

static void test_rigfile(void)
{
	char err[256];
	const struct rig_cmd *c;

	CHECK(rigfile_load(&G_DEF, "rigs/X6100.rig", err, sizeof(err)) == 0);
	CHECK(strcmp(G_DEF.model, "X6100") == 0);
	CHECK(strcmp(G_DEF.version, "2.10") == 0);
	CHECK(G_DEF.civ_address == 97);
	CHECK(G_DEF.spect_seq_max == 11);
	CHECK(G_DEF.spect_amp_max == 160);
	CHECK(G_DEF.spect_len_max == 475);
	CHECK(G_DEF.has_spectrum && G_DEF.has_transmit && G_DEF.has_fd_comms && !G_DEF.has_command29);
	CHECK(G_DEF.n_cmds == 100);
	CHECK(G_DEF.n_periodic == 32);
	CHECK(G_DEF.n_modes == 6);
	CHECK(G_DEF.n_filters == 3);
	CHECK(G_DEF.n_spans == 6);
	CHECK(G_DEF.n_meters == 42);
	CHECK(strcmp(G_DEF.spans[4].name, "\xc2\xb1" "25 kHz") == 0);
	CHECK(G_DEF.spans[4].freq == 25000);

	c = rigfile_cmd(&G_DEF, "S Meter");
	CHECK(c != NULL && c->n == 2 && c->bytes[0] == 0x15 && c->bytes[1] == 0x02 && c->max == 255);
	c = rigfile_cmd(&G_DEF, "Selected Freq");
	CHECK(c != NULL && c->n == 2 && c->bytes[0] == 0x25 && c->bytes[1] == 0x00 && c->get && c->set);
	c = rigfile_cmd(&G_DEF, "Freq (TRX)");
	CHECK(c != NULL && c->n == 1 && c->bytes[0] == 0x00);

	// The dual-receiver Icoms load too, whatever their file version
	CHECK(rigfile_load(&G_DEF, "rigs/IC-785x.rig", err, sizeof(err)) == 0);
	CHECK(G_DEF.civ_address == 0x8e && G_DEF.receivers == 2);
	CHECK(rigfile_load(&G_DEF, "rigs/IC-7610.rig", err, sizeof(err)) == 0);
	CHECK(G_DEF.receivers == 2);
	CHECK(rigfile_load(&G_DEF, "rigs/IC-7760.rig", err, sizeof(err)) == 0);
	CHECK(G_DEF.receivers == 2);

	// Addition 81: the attenuator / preamp steps per band. IC-7110: only 20 dB up to 74.8 MHz,
	// 10 dB above, P.AMP 2 on HF / 50 MHz only; IC-705: no attenuator and one preamp on
	// V / UHF; a rig without the keys: all of them everywhere
	{
		struct rig_named l[RIG_MAX_SIMPLE];

		CHECK(rigfile_load(&G_DEF, "rigs/IC-7110.rig", err, sizeof(err)) == 0);
		CHECK(rigfile_attenuators_at(&G_DEF, 7100000, l) == 2 && l[0].num == 0 && l[1].num == 20);
		CHECK(rigfile_attenuators_at(&G_DEF, 70200000, l) == 2 && l[1].num == 20);	/* 4 m: HF's */
		CHECK(rigfile_attenuators_at(&G_DEF, 133350000, l) == 2 && l[0].num == 0 && l[1].num == 10);
		CHECK(rigfile_attenuators_at(&G_DEF, 0, l) == 3);	/* not known: all */
		CHECK(rigfile_preamps_at(&G_DEF, 3630000, l) == 3);
		CHECK(rigfile_preamps_at(&G_DEF, 145500000, l) == 2 && l[1].num == 1);
		CHECK(rigfile_load(&G_DEF, "rigs/IC-705.rig", err, sizeof(err)) == 0);
		CHECK(rigfile_attenuators_at(&G_DEF, 145500000, l) == 0);
		CHECK(rigfile_attenuators_at(&G_DEF, 14100000, l) >= 2);
		CHECK(rigfile_preamps_at(&G_DEF, 433500000, l) == 2);
		CHECK(rigfile_load(&G_DEF, "rigs/IC-7610.rig", err, sizeof(err)) == 0);
		CHECK(rigfile_attenuators_at(&G_DEF, 50100000, l) == G_DEF.n_attenuators);
		CHECK(rigfile_preamps_at(&G_DEF, 50100000, l) == G_DEF.n_preamps);
	}

	// IC-9700: the MAIN / SUB band exchange (07 B0) can be sent (CHANGE); no M=S, the
	// two receivers are never on one band
	CHECK(rigfile_load(&G_DEF, "rigs/IC-9700.rig", err, sizeof(err)) == 0);
	CHECK(G_DEF.receivers == 2);
	c = rigfile_cmd(&G_DEF, "VFO Swap M/S");
	CHECK(c != NULL && c->n == 2 && c->bytes[0] == 0x07 && c->bytes[1] == 0xb0 && c->set);
	CHECK(rigfile_cmd(&G_DEF, "VFO Equal MS") == NULL);

	// Directory scan by CI-V address
	CHECK(rigfile_find(&G_DEF, "rigs", 0x61, err, sizeof(err)) == 0);
	CHECK(strcmp(G_DEF.model, "X6100") == 0);
	CHECK(rigfile_find(&G_DEF, "rigs", 0x55, err, sizeof(err)) != 0);
	CHECK(strcmp(err, "unknown model 0x55: no rig file") == 0);
}

static void tick_n(int n, int64_t *t)
{
	int i;

	for (i = 0; i < n; i++) {
		*t += G_RIG.interval_ms;
		rig_tick(&G_RIG, *t);
	}
}

static void test_detect_and_poll(void)
{
	static const uint8_t C_ID_QUERY[] = { 0xfe, 0xfe, 0x00, 0xe1, 0x19, 0x00, 0xfd };
	static const uint8_t C_ID_REPLY[] = { 0xfe, 0xfe, 0xe1, 0x61, 0x19, 0x00, 0x61, 0xfd };
	static const uint8_t C_SMETER[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x15, 0x02, 0xfd };
	static const uint8_t C_FREQ[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x25, 0x00, 0xfd };
	static const uint8_t C_SCOPE_ON[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x27, 0x10, 0x01, 0xfd };
	static const uint8_t C_SCOPE_OUT[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x27, 0x11, 0x01, 0xfd };
	static const uint8_t C_SCOPE_HOLD[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x27, 0x17, 0x00, 0xfd };
	int64_t t = 0;
	const struct rig_cmd *hold;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	CHECK(G_RIG.interval_ms == 250);

	// Counter 1: nothing, 2: Highest (empty), 3: High -> Transceiver ID broadcast
	tick_n(3, &t);
	CHECK(G.n == 1);
	CHECK(sent(C_ID_QUERY, sizeof(C_ID_QUERY)));

	// Our own broadcast echoed (to 00 from E1) is ignored
	feed(C_ID_QUERY, sizeof(C_ID_QUERY));
	CHECK(!G_RIG.have_caps);

	// Reply: rig file loaded, interval from 115200 baud with FD comms = 25 ms
	feed(C_ID_REPLY, sizeof(C_ID_REPLY));
	CHECK(G_RIG.have_caps);
	CHECK(G_RIG.civ_addr == 0x61);
	CHECK(G_RIG.st.rig_valid && G_RIG.st.model_id == 0x61);
	CHECK(strcmp(G_RIG.st.model, "X6100") == 0);
	CHECK(G_RIG.interval_ms == 25);
	CHECK((G.groups & RADIO_CHG_RIG) != 0);

	// Immediate reads of all periodic commands drain first, then the scheduler
	G.n = 0;
	tick_n(200, &t);
	CHECK(sent(C_SMETER, sizeof(C_SMETER)));
	CHECK(sent(C_FREQ, sizeof(C_FREQ)));
	CHECK(sent(C_SCOPE_ON, sizeof(C_SCOPE_ON)));
	CHECK(sent(C_SCOPE_OUT, sizeof(C_SCOPE_OUT)));

	// Scope commands get the receiver byte appended
	hold = rigfile_cmd(&G_RIG.def, "Scope Hold");
	CHECK(hold != NULL && hold->bytes[0] == 0x27 && hold->bytes[1] == 0x17);
	CHECK(sent(C_SCOPE_HOLD, sizeof(C_SCOPE_HOLD)));

	// Highest (S meter) is polled every second tick once the immediates are done
	{
		size_t k;
		int smeter = 0;

		G.n = 0;
		tick_n(100, &t);
		for (k = 0; k < G.n && k < C_MAX_OUT; k++) {
			if (G.len[k] == sizeof(C_SMETER) && memcmp(G.f[k], C_SMETER, sizeof(C_SMETER)) == 0)
				smeter++;
		}
		CHECK(smeter >= 44 && smeter <= 52);
	}

	// TX meters (2026-11-17): the rig reports TX: Power and SWR meter are polled; back
	// on RX they are not any more
	{
		static const uint8_t C_TX_ON[] = { 0xfe, 0xfe, 0xe1, 0x61, 0x1c, 0x00, 0x01, 0xfd };
		static const uint8_t C_TX_OFF[] = { 0xfe, 0xfe, 0xe1, 0x61, 0x1c, 0x00, 0x00, 0xfd };
		static const uint8_t C_PO[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x15, 0x11, 0xfd };
		static const uint8_t C_SWR[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x15, 0x12, 0xfd };

		G.n = 0;
		tick_n(100, &t);
		CHECK(!sent(C_PO, sizeof(C_PO)));
		feed(C_TX_ON, sizeof(C_TX_ON));
		G.n = 0;
		tick_n(100, &t);
		CHECK(sent(C_PO, sizeof(C_PO)));
		CHECK(sent(C_SWR, sizeof(C_SWR)));
		feed(C_TX_OFF, sizeof(C_TX_OFF));
		G.n = 0;
		tick_n(100, &t);
		CHECK(!sent(C_PO, sizeof(C_PO)));
		CHECK(!sent(C_SWR, sizeof(C_SWR)));
	}
}

static void test_decode(void)
{
	// 25 00: selected freq 1.395 MHz (BCD, least significant byte first)
	static const uint8_t C_F[] = { 0xfe, 0xfe, 0xe1, 0x61, 0x25, 0x00, 0x00, 0x50, 0x39, 0x01, 0x00, 0xfd };
	// 25 01: unselected freq 7.074 MHz
	static const uint8_t C_F2[] = { 0xfe, 0xfe, 0xe1, 0x61, 0x25, 0x01, 0x00, 0x40, 0x07, 0x07, 0x00, 0xfd };
	// 00: transceive freq broadcast to 00
	static const uint8_t C_TRX[] = { 0xfe, 0xfe, 0x00, 0x61, 0x00, 0x00, 0x60, 0x39, 0x01, 0x00, 0xfd };
	// 26 00: mode AM (reg 2), data 0, filter 1
	static const uint8_t C_M[] = { 0xfe, 0xfe, 0xe1, 0x61, 0x26, 0x00, 0x02, 0x00, 0x01, 0xfd };
	// 15 02: S meter 0120 BCD
	static const uint8_t C_S[] = { 0xfe, 0xfe, 0xe1, 0x61, 0x15, 0x02, 0x01, 0x20, 0xfd };
	// 16 12: AGC 2
	static const uint8_t C_AGC[] = { 0xfe, 0xfe, 0xe1, 0x61, 0x16, 0x12, 0x02, 0xfd };
	// Unknown command
	static const uint8_t C_UNK[] = { 0xfe, 0xfe, 0xe1, 0x61, 0x7e, 0x7e, 0xfd };
	// Frame split across two CI-V packets
	static const uint8_t C_A[] = { 0xfe, 0xfe, 0xe1, 0x61, 0x15 };
	static const uint8_t C_B[] = { 0x02, 0x02, 0x41, 0xfd };

	G.groups = 0;
	feed(C_F, sizeof(C_F));
	CHECK(G_RIG.st.rx[0].freq_valid[0]);
	CHECK(G_RIG.st.rx[0].freq_hz[0] == 1395000);
	CHECK((G.groups & RADIO_CHG_FREQ) != 0);

	feed(C_F2, sizeof(C_F2));
	CHECK(G_RIG.st.rx[0].freq_hz[1] == 7074000);

	feed(C_TRX, sizeof(C_TRX));
	CHECK(G_RIG.st.rx[0].freq_hz[0] == 1396000);

	feed(C_M, sizeof(C_M));
	CHECK(G_RIG.st.rx[0].mode[0].valid);
	CHECK(strcmp(G_RIG.st.rx[0].mode[0].name, "AM") == 0);
	CHECK(strcmp(G_RIG.st.rx[0].mode[0].filter_name, "FIL1") == 0);

	feed(C_S, sizeof(C_S));
	CHECK(G_RIG.st.meter[RADIO_METER_S].valid);
	CHECK(G_RIG.st.meter[RADIO_METER_S].raw == 120);

	feed(C_AGC, sizeof(C_AGC));
	CHECK(G_RIG.st.agc.valid && G_RIG.st.agc.value == 2);

	feed(C_UNK, sizeof(C_UNK));
	CHECK(G_RIG.st.frames_unmatched == 1);

	feed(C_A, sizeof(C_A));
	feed(C_B, sizeof(C_B));
	CHECK(G_RIG.st.meter[RADIO_METER_S].raw == 241);
}

static void test_meter_cal(void)
{
	size_t i;
	int prev_val = -1;
	double prev_act = 0.0;
	int found = 0;

	// Recompute an interpolated S-meter point from the rig file itself
	for (i = 0; i < G_RIG.def.n_meters; i++) {
		const struct rig_meter *m = &G_RIG.def.meters[i];

		if (strcmp(m->meter, "S-Meter") != 0)
			continue;
		if (prev_val >= 0 && m->rig_val - prev_val >= 2 && !found) {
			const int mid = (prev_val + m->rig_val) / 2;
			const double want = m->actual - ((double)(m->rig_val - mid) * (m->actual - prev_act)) /
				(double)(m->rig_val - prev_val);
			uint8_t f[] = { 0xfe, 0xfe, 0xe1, 0x61, 0x15, 0x02, 0x00, 0x00, 0xfd };

			f[6] = (uint8_t)(mid / 100);
			f[7] = (uint8_t)((((mid / 10) % 10) << 4) | (mid % 10));
			feed(f, sizeof(f));
			CHECK(G_RIG.st.meter[RADIO_METER_S].raw == mid);
			CHECK(G_RIG.st.meter[RADIO_METER_S].cal > want - 1e-9 && G_RIG.st.meter[RADIO_METER_S].cal < want + 1e-9);
			found = 1;
		}
		prev_val = m->rig_val;
		prev_act = m->actual;
	}
	CHECK(found);
}

//
// One Scope Wave Data frame: 27 00 <rx> <payload>
//

static void scope_frame(const uint8_t *payload, size_t n)
{
	uint8_t f[128];

	f[0] = 0xfe;
	f[1] = 0xfe;
	f[2] = 0xe1;
	f[3] = 0x61;
	f[4] = 0x27;
	f[5] = 0x00;
	f[6] = 0x00;
	memcpy(f + 7, payload, n);
	f[7 + n] = 0xfd;
	feed(f, 8 + n);
}

// Recurring queue entries of a command, over all priorities
static int recurring_count(const char *type)
{
	const int cmd = rig_cmd_index(&G_RIG, type);
	int n = 0;

	for (size_t p = 0; p < RIG_PRIO_COUNT; p++)
		for (size_t i = 0; i < G_RIG.q[p].n; i++)
			n += G_RIG.q[p].items[i].recurring && G_RIG.q[p].items[i].cmd == cmd;

	return n;
}

static void test_scope(void)
{
	// seq 01/11, center mode, center 1.395 MHz, half span 24 kHz, in range
	static const uint8_t C_HDR[] = {
		0x01, 0x11, 0x00,
		0x00, 0x50, 0x39, 0x01, 0x00,
		0x00, 0x40, 0x02, 0x00, 0x00,
		0x00
	};
	uint8_t p[64];
	int s;
	int k;
	const struct radio_scope_row *row = &G_RIG.row[0];

	// Scope On/Off recurs until the first row (wfview deletes it then: sent on, it
	// put the rig back on its scope screen several times a second)
	CHECK(recurring_count("Scope On/Off") == 1);

	G.groups = 0;
	scope_frame(C_HDR, sizeof(C_HDR));
	CHECK(G_RIG.st.scope_rows == 0);
	CHECK(recurring_count("Scope On/Off") == 1);

	// Sequences 2..11: 9 x 50 + 25 = 475 bins (IC-705 layout)
	for (s = 2; s <= 11; s++) {
		const int n = s < 11 ? 50 : 25;

		p[0] = (uint8_t)(((s / 10) << 4) | (s % 10));
		p[1] = 0x11;
		for (k = 0; k < n; k++)
			p[2 + k] = (uint8_t)(s * 10 + k % 10);
		scope_frame(p, (size_t)(2 + n));
	}

	CHECK(G_RIG.st.scope_rows == 1);
	CHECK(recurring_count("Scope On/Off") == 0);	/* deleted with the first row */
	CHECK((G.groups & RADIO_CHG_SCOPE) != 0);
	CHECK(row->valid && !row->oor);
	CHECK(row->len == 475);
	CHECK(row->low_hz == 1371000);
	CHECK(row->high_hz == 1419000);
	CHECK(row->bins[0] == 20 && row->bins[474] == 110 + 4);

	// Out of order: seq 3 without seq 2 drops the row
	scope_frame(C_HDR, sizeof(C_HDR));
	p[0] = 0x03;
	p[1] = 0x11;
	scope_frame(p, 52);
	for (s = 4; s <= 11; s++) {
		p[0] = (uint8_t)(((s / 10) << 4) | (s % 10));
		scope_frame(p, s < 11 ? 52 : 27);
	}
	CHECK(G_RIG.st.scope_rows == 1);
}

static void test_unknown_model(void)
{
	static const uint8_t C_ID_REPLY[] = { 0xfe, 0xfe, 0xe1, 0x55, 0x19, 0x00, 0x55, 0xfd };

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	feed(C_ID_REPLY, sizeof(C_ID_REPLY));
	CHECK(G_RIG.failed);
	CHECK(strcmp(G.err, "unknown model 0x55: no rig file") == 0);
}

//
// Addition 8: the selected receiver polled on a two-receiver rig (IC-7610), not on a
// one-receiver rig (X6100); a change of it re-reads both receivers' frequency
//

static size_t count_sent(const uint8_t *frame, size_t len)
{
	size_t i;
	size_t n = 0;

	for (i = 0; i < G.n && i < C_MAX_OUT; i++) {
		if (G.len[i] == len && memcmp(G.f[i], frame, len) == 0)
			n++;
	}
	return n;
}

static void test_selected_receiver(void)
{
	static const uint8_t C_ID_7610[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x19, 0x00, 0x98, 0xfd };
	static const uint8_t C_ASK_7610[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x07, 0xd2, 0xfd };
	static const uint8_t C_SUB_7610[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x07, 0xd2, 0x01, 0xfd };
	static const uint8_t C_RXF0_7610[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x25, 0x00, 0xfd };
	static const uint8_t C_RXF1_7610[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x25, 0x01, 0xfd };
	static const uint8_t C_ID_X6100[] = { 0xfe, 0xfe, 0xe1, 0x61, 0x19, 0x00, 0x61, 0xfd };
	static const uint8_t C_ASK_X6100[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x07, 0xd2, 0xfd };
	int64_t t = 0;

	//
	// IC-7610: asked again and again, as a recurring poll
	//
	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_7610, sizeof(C_ID_7610));
	CHECK(G_RIG.have_caps && G_RIG.st.receivers == 2);
	CHECK(G_RIG.st.rx_absolute);	/* addition 34: 25 / 26 00 and 01 are MAIN and SUB */
	tick_n(300, &t);
	G.n = 0;
	tick_n(400, &t);
	CHECK(count_sent(C_ASK_7610, sizeof(C_ASK_7610)) >= 3);

	//
	// SUB pressed on the rig: rx_selected follows, both receivers are read again
	//
	CHECK(!G_RIG.st.rx_selected.valid || G_RIG.st.rx_selected.value == 0);
	G.n = 0;
	feed(C_SUB_7610, sizeof(C_SUB_7610));
	CHECK(G_RIG.st.rx_selected.valid && G_RIG.st.rx_selected.value == 1);
	tick_n(20, &t);
	CHECK(sent(C_RXF0_7610, sizeof(C_RXF0_7610)));
	CHECK(sent(C_RXF1_7610, sizeof(C_RXF1_7610)));

	//
	// X6100 (one receiver): never asked
	//
	memset(&G, 0, sizeof(G));
	t = 0;
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_X6100, sizeof(C_ID_X6100));
	CHECK(G_RIG.have_caps && G_RIG.st.receivers == 1);
	G.n = 0;
	tick_n(700, &t);
	CHECK(count_sent(C_ASK_X6100, sizeof(C_ASK_X6100)) == 0);
}

//
// Addition 9: one receiver set and tuned directly with RX Frequency and its
// receiver byte (IC-7610); a one-receiver rig has no receiver 1
//

static void drain(int64_t *t);

static void test_rx_freq(void)
{
	static const uint8_t C_ID_7610[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x19, 0x00, 0x98, 0xfd };
	static const uint8_t C_SUB_7076[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x25, 0x01, 0x00, 0x60, 0x07, 0x07, 0x00, 0xfd };
	static const uint8_t C_SUB_ASK[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x25, 0x01, 0xfd };
	static const uint8_t C_SUB_7074[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x25, 0x01, 0x00, 0x40, 0x07, 0x07, 0x00, 0xfd };
	static const uint8_t C_MAIN_14074[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x25, 0x00, 0x00, 0x40, 0x07, 0x14, 0x00, 0xfd };
	static const uint8_t C_ID_X6100[] = { 0xfe, 0xfe, 0xe1, 0x61, 0x19, 0x00, 0x61, 0xfd };
	int64_t t = 0;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_7610, sizeof(C_ID_7610));
	CHECK(G_RIG.have_caps);
	drain(&t);

	//
	// The unselected receiver set: 25 01 + frequency; the model shows it at once and
	// the set is read back
	//
	G.n = 0;
	CHECK(rig_set_rx_freq(&G_RIG, 1, 7076000) == 0);
	CHECK(G_RIG.st.rx[1].freq_valid[0] && G_RIG.st.rx[1].freq_hz[0] == 7076000);
	drain(&t);
	CHECK(sent(C_SUB_7076, sizeof(C_SUB_7076)));
	CHECK(sent(C_SUB_ASK, sizeof(C_SUB_ASK)));

	//
	// Tuned two 1 kHz steps down from there; the selected receiver set too
	//
	G.n = 0;
	CHECK(rig_tune_rx(&G_RIG, 1, -2, 1000) == 0);
	drain(&t);
	CHECK(sent(C_SUB_7074, sizeof(C_SUB_7074)));
	G.n = 0;
	CHECK(rig_set_rx_freq(&G_RIG, 0, 14074000) == 0);
	drain(&t);
	CHECK(sent(C_MAIN_14074, sizeof(C_MAIN_14074)));
	CHECK(rig_set_rx_freq(&G_RIG, 2, 14074000) == RIG_ERR_RANGE);

	//
	// One receiver: no receiver 1
	//
	memset(&G, 0, sizeof(G));
	t = 0;
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_X6100, sizeof(C_ID_X6100));
	CHECK(G_RIG.have_caps && G_RIG.st.receivers == 1);
	CHECK(rig_set_rx_freq(&G_RIG, 1, 7076000) == RIG_ERR_RANGE);
	CHECK(rig_set_rx_freq(&G_RIG, 0, 7076000) == 0);
}

//
// Addition 10: scope controls an RS-BA1 style scope window needs (IC-7610): REF
// level in tenths of a dB both ways, VBW per receiver, single / dual scope
//

static void test_scope_controls(void)
{
	static const uint8_t C_ID_7610[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x19, 0x00, 0x98, 0xfd };
	static const uint8_t C_REF_SUB[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x27, 0x19, 0x01, 0x12, 0x50, 0x01, 0xfd };
	static const uint8_t C_VBW_MAIN[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x27, 0x1d, 0x00, 0x01, 0xfd };
	static const uint8_t C_DUAL[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x27, 0x13, 0x01, 0xfd };
	static const uint8_t C_OUTPUT[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x27, 0x11, 0x01, 0xfd };
	static const uint8_t C_SET_REF[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x19, 0x00, 0x12, 0x50, 0x01, 0xfd };
	static const uint8_t C_SET_REF_POS[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x19, 0x01, 0x00, 0x50, 0x00, 0xfd };
	static const uint8_t C_SET_VBW[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x1d, 0x01, 0x01, 0xfd };
	static const uint8_t C_SET_DUAL[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x13, 0x01, 0xfd };
	static const uint8_t C_GET_REF_MAIN[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x19, 0x00, 0xfd };
	static const uint8_t C_GET_REF_SUB[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x19, 0x01, 0xfd };
	static const uint8_t C_GET_VBW_MAIN[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x1d, 0x00, 0xfd };
	static const uint8_t C_GET_VBW_SUB[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x1d, 0x01, 0xfd };
	static const uint8_t C_GET_CT_MAIN[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x1c, 0x00, 0xfd };
	static const uint8_t C_GET_CT_SUB[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x1c, 0x01, 0xfd };
	static const uint8_t C_CT_SUB_IN[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x27, 0x1c, 0x01, 0x02, 0xfd };
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_7610, sizeof(C_ID_7610));
	CHECK(G_RIG.have_caps);
	drain(&t);

	//
	// REF and VBW of both receivers read at start-up (addition 11): queued at
	// Immediate after the first reads of the polled commands: some 2.5 s in on an
	// IC-7610 at 25 ms a tick (within 200 ticks here, with the drain above), not
	// after the Medium High rotation (some 23 ticks a step)
	//
	for (ticks = 0; ticks < 300 && !sent(C_GET_CT_SUB, sizeof(C_GET_CT_SUB)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_REF_MAIN, sizeof(C_GET_REF_MAIN)));
	CHECK(sent(C_GET_REF_SUB, sizeof(C_GET_REF_SUB)));
	CHECK(sent(C_GET_VBW_MAIN, sizeof(C_GET_VBW_MAIN)));
	CHECK(sent(C_GET_VBW_SUB, sizeof(C_GET_VBW_SUB)));
	CHECK(sent(C_GET_CT_MAIN, sizeof(C_GET_CT_MAIN)));
	CHECK(sent(C_GET_CT_SUB, sizeof(C_GET_CT_SUB)));
	feed(C_CT_SUB_IN, sizeof(C_CT_SUB_IN));
	CHECK(G_RIG.st.rx[1].scope.center_type.valid && G_RIG.st.rx[1].scope.center_type.value == 2);
	CHECK(ticks < 140);

	//
	// Decoding
	//
	feed(C_REF_SUB, sizeof(C_REF_SUB));
	CHECK(G_RIG.st.rx[1].scope.ref.valid && G_RIG.st.rx[1].scope.ref.value == -125);
	feed(C_VBW_MAIN, sizeof(C_VBW_MAIN));
	CHECK(G_RIG.st.rx[0].scope.vbw.valid && G_RIG.st.rx[0].scope.vbw.value == 1);
	CHECK(!G_RIG.st.rx[1].scope.vbw.valid);
	feed(C_DUAL, sizeof(C_DUAL));
	CHECK(G_RIG.st.scope_dual.valid && G_RIG.st.scope_dual.value == 1);
	feed(C_OUTPUT, sizeof(C_OUTPUT));
	CHECK(G_RIG.st.scope_output.valid && G_RIG.st.scope_output.value == 1);

	//
	// REF level: -12.5 dB on MAIN, +0.5 dB on SUB; off the 0.5 dB grid or past 30 dB refused
	//
	G.n = 0;
	CHECK(rig_set_value(&G_RIG, "Scope Ref", 0, -125) == 0);
	CHECK(rig_set_value(&G_RIG, "Scope Ref", 1, 5) == 0);
	CHECK(rig_set_value(&G_RIG, "Scope Ref", 0, 3) == RIG_ERR_RANGE);
	CHECK(rig_set_value(&G_RIG, "Scope Ref", 0, -305) == RIG_ERR_RANGE);
	drain(&t);
	CHECK(sent(C_SET_REF, sizeof(C_SET_REF)));
	CHECK(sent(C_SET_REF_POS, sizeof(C_SET_REF_POS)));

	//
	// VBW on SUB: sent with the receiver byte, shown at once
	//
	G.n = 0;
	CHECK(rig_set_value(&G_RIG, "Scope VBW", 1, 1) == 0);
	CHECK(G_RIG.st.rx[1].scope.vbw.valid && G_RIG.st.rx[1].scope.vbw.value == 1);
	drain(&t);
	CHECK(sent(C_SET_VBW, sizeof(C_SET_VBW)));

	//
	// Both receivers' scopes
	//
	G.n = 0;
	CHECK(rig_set_value(&G_RIG, "Scope Single/Dual", 0, 1) == 0);
	drain(&t);
	CHECK(sent(C_SET_DUAL, sizeof(C_SET_DUAL)));
}


//
// Phase 4: run the scheduler until the queue is idle, collecting frames
//

static void drain(int64_t *t)
{
	int i;

	for (i = 0; i < 60; i++) {
		*t += G_RIG.interval_ms;
		rig_tick(&G_RIG, *t);
	}
}

static int sent_bytes(const uint8_t *b, size_t n)
{
	return sent(b, n);
}

//
// Addition 12: sets at Immediate go ahead of the start-up reads and keep their
// order; the scope is switched on and its data asked for first
//

static int sent_at(const uint8_t *frame, size_t len)
{
	size_t i;

	for (i = 0; i < G.n && i < C_MAX_OUT; i++) {
		if (G.len[i] == len && memcmp(G.f[i], frame, len) == 0)
			return (int)i;
	}
	return -1;
}

static void test_set_order(void)
{
	static const uint8_t C_ID_7610[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x19, 0x00, 0x98, 0xfd };
	static const uint8_t C_SCOPE_ON[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x10, 0x01, 0xfd };
	static const uint8_t C_SCOPE_OUT[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x11, 0x01, 0xfd };
	static const uint8_t C_HOLD_ON[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x17, 0x00, 0x01, 0xfd };
	static const uint8_t C_SLOW[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x1a, 0x00, 0x02, 0xfd };
	static const uint8_t C_ON_ASK[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x10, 0xfd };
	static const uint8_t C_HOLD_ASK[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x17, 0x00, 0xfd };
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_7610, sizeof(C_ID_7610));
	CHECK(G_RIG.have_caps);

	// The first frames once the rig is known: VFO Main/Sub Band (addition 8, its first
	// read queued last), then the scope switched on, each set read back next (addition 13)
	G.n = 0;
	for (ticks = 0; ticks < 100 && G.n < 6; ticks++)
		tick_n(1, &t);
	CHECK(sent_at(C_SCOPE_ON, sizeof(C_SCOPE_ON)) == 1);
	CHECK(sent_at(C_ON_ASK, sizeof(C_ON_ASK)) == 2);
	CHECK(sent_at(C_SCOPE_OUT, sizeof(C_SCOPE_OUT)) == 3);

	// Two sets while the start-up reads wait: out at once, in order, each read back next
	G.n = 0;
	CHECK(rig_set_value(&G_RIG, "Scope Hold", 0, 1) == 0);
	CHECK(rig_set_value(&G_RIG, "Scope Speed", 0, 2) == 0);
	for (ticks = 0; ticks < 100 && G.n < 6; ticks++)
		tick_n(1, &t);
	CHECK(sent_at(C_HOLD_ON, sizeof(C_HOLD_ON)) == 0);
	CHECK(sent_at(C_HOLD_ASK, sizeof(C_HOLD_ASK)) == 1);
	CHECK(sent_at(C_SLOW, sizeof(C_SLOW)) == 2);
}

//
// Addition 13: values per receiver on a Command29 rig, the new decodes and sets,
// the start-up reads of what the rig file does not poll (IC-7610)
//

static void test_per_receiver(void)
{
	static const uint8_t C_ID_7610[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x19, 0x00, 0x98, 0xfd };
	static const uint8_t C_AF_MAIN[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x29, 0x00, 0x14, 0x01, 0x01, 0x28, 0xfd };
	static const uint8_t C_AF_SUB[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x29, 0x01, 0x14, 0x01, 0x00, 0x64, 0xfd };
	static const uint8_t C_S_MAIN[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x29, 0x00, 0x15, 0x02, 0x01, 0x20, 0xfd };
	static const uint8_t C_S_SUB[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x29, 0x01, 0x15, 0x02, 0x00, 0x45, 0xfd };
	static const uint8_t C_ANT_SUB[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x29, 0x01, 0x12, 0x01, 0x01, 0xfd };
	static const uint8_t C_NOTCH_SUB[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x29, 0x01, 0x16, 0x48, 0x01, 0xfd };
	static const uint8_t C_NOTCH_POS[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x14, 0x0d, 0x01, 0x28, 0xfd };
	static const uint8_t C_RIT[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x21, 0x00, 0x50, 0x12, 0x01, 0xfd };
	static const uint8_t C_TPF_MAIN[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x29, 0x00, 0x16, 0x4f, 0x01, 0xfd };
	static const uint8_t C_SET_RIT[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x21, 0x00, 0x50, 0x12, 0x01, 0xfd };
	static const uint8_t C_SET_ANT_SUB[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x29, 0x01, 0x12, 0x00, 0x01, 0xfd };
	static const uint8_t C_SET_RXANT_SUB[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x29, 0x01, 0x12, 0x01, 0x00, 0xfd };
	static const uint8_t C_SET_NOTCH_SUB[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x29, 0x01, 0x16, 0x48, 0x00, 0xfd };
	static const uint8_t C_SET_AF_SUB[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x29, 0x01, 0x14, 0x01, 0x02, 0x00, 0xfd };
	static const uint8_t C_GET_AF_MAIN[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x29, 0x00, 0x14, 0x01, 0xfd };
	static const uint8_t C_GET_AF_SUB[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x29, 0x01, 0x14, 0x01, 0xfd };
	static const uint8_t C_GET_RIT[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x21, 0x00, 0xfd };
	static const uint8_t C_GET_APF_SUB[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x29, 0x01, 0x16, 0x32, 0xfd };
	const struct radio_state *st = &G_RIG.st;
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_7610, sizeof(C_ID_7610));
	CHECK(G_RIG.have_caps && st->receivers == 2);

	//
	// Start-up reads: AF Gain of both receivers, APF of SUB, RIT once (not Command29)
	//
	G.n = 0;
	for (ticks = 0; ticks < 600 && !sent(C_GET_RIT, sizeof(C_GET_RIT)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_AF_MAIN, sizeof(C_GET_AF_MAIN)));
	CHECK(sent(C_GET_AF_SUB, sizeof(C_GET_AF_SUB)));
	CHECK(sent(C_GET_APF_SUB, sizeof(C_GET_APF_SUB)));
	CHECK(sent(C_GET_RIT, sizeof(C_GET_RIT)));
	CHECK(ticks < 300);

	//
	// Each receiver its own AF gain and S meter; the single fields the last answer (the
	// S meter: MAIN's, receiver 0)
	//
	feed(C_AF_MAIN, sizeof(C_AF_MAIN));
	feed(C_AF_SUB, sizeof(C_AF_SUB));
	CHECK(st->rx[0].af_gain.valid && st->rx[0].af_gain.value == 128);
	CHECK(st->rx[1].af_gain.valid && st->rx[1].af_gain.value == 64);
	CHECK(st->af_gain.value == 64);
	feed(C_S_MAIN, sizeof(C_S_MAIN));
	feed(C_S_SUB, sizeof(C_S_SUB));
	CHECK(st->rx[0].s_meter.valid && st->rx[0].s_meter.raw == 120);
	CHECK(st->rx[1].s_meter.valid && st->rx[1].s_meter.raw == 45);
	CHECK(st->meter[RADIO_METER_S].raw == 120);	/* MAIN's: SUB's is not put in it (2026-12-02) */

	//
	// New decodes: antenna with RX-ANT, manual notch and TPF per receiver, the notch
	// position (not Command29: the single field only), RIT -1.25 kHz
	//
	feed(C_ANT_SUB, sizeof(C_ANT_SUB));
	CHECK(st->rx[1].antenna.valid && st->rx[1].antenna.value == 1);
	CHECK(st->rx[1].antenna_rx.valid && st->rx[1].antenna_rx.value == 1);
	CHECK(!st->rx[0].antenna.valid);
	feed(C_NOTCH_SUB, sizeof(C_NOTCH_SUB));
	CHECK(st->rx[1].manual_notch.valid && st->rx[1].manual_notch.value == 1);
	CHECK(!st->rx[0].manual_notch.valid);
	feed(C_TPF_MAIN, sizeof(C_TPF_MAIN));
	CHECK(st->rx[0].twin_peak.valid && st->rx[0].twin_peak.value == 1);
	feed(C_NOTCH_POS, sizeof(C_NOTCH_POS));
	CHECK(st->notch_pos.valid && st->notch_pos.value == 128);
	CHECK(!st->rx[0].notch_pos.valid && !st->rx[1].notch_pos.valid);
	feed(C_RIT, sizeof(C_RIT));
	CHECK(st->rit_hz.valid && st->rit_hz.value == -1250);

	//
	// Sets: with the receiver prefix where Command29; RIT in Hz; the antenna with
	// its RX-ANT byte as read
	//
	G.n = 0;
	CHECK(rig_set_value(&G_RIG, "RIT Frequency", 0, -1250) == 0);
	CHECK(rig_set_value(&G_RIG, "RIT Frequency", 0, 10000) == RIG_ERR_RANGE);
	CHECK(rig_set_value(&G_RIG, "Antenna", 1, 0) == 0);
	CHECK(rig_set_value(&G_RIG, "Antenna", 1, 2) == RIG_ERR_RANGE);
	CHECK(rig_set_value(&G_RIG, "Manual Notch", 1, 0) == 0);
	CHECK(rig_set_value(&G_RIG, "AF Gain", 1, 200) == 0);
	for (ticks = 0; ticks < 100 && G.n < 8; ticks++)
		tick_n(1, &t);
	CHECK(sent(C_SET_RIT, sizeof(C_SET_RIT)));
	CHECK(sent(C_SET_ANT_SUB, sizeof(C_SET_ANT_SUB)));
	CHECK(sent(C_SET_NOTCH_SUB, sizeof(C_SET_NOTCH_SUB)));
	CHECK(sent(C_SET_AF_SUB, sizeof(C_SET_AF_SUB)));

	//
	// Addition 72: RX-ANT off on SUB: its antenna as read (ANT2) with 00; MAIN has no
	// antenna read yet
	//
	G.n = 0;
	CHECK(rig_set_value(&G_RIG, RIG_RX_ANT, 1, 0) == 0);
	CHECK(rig_set_value(&G_RIG, RIG_RX_ANT, 1, 2) == RIG_ERR_RANGE);
	CHECK(rig_set_value(&G_RIG, RIG_RX_ANT, 0, 1) == RIG_ERR_RANGE);
	for (ticks = 0; ticks < 100 && G.n < 1; ticks++)
		tick_n(1, &t);
	CHECK(sent(C_SET_RXANT_SUB, sizeof(C_SET_RXANT_SUB)));
	CHECK(st->rx[1].antenna_rx.valid && st->rx[1].antenna_rx.value == 1);	/* as read: left to the rig's answer */
}

//
// Addition 14: CW pitch in Hz and key speed in WPM settable, round trip through the
// decode (IC-7610)
//

static void test_cw_settings(void)
{
	static const uint8_t C_ID_7610[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x19, 0x00, 0x98, 0xfd };
	static const uint8_t C_PITCH_600[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x14, 0x09, 0x01, 0x28, 0xfd };
	static const uint8_t C_WPM_20[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x14, 0x0c, 0x00, 0x85, 0xfd };
	static const uint8_t C_PITCH_IN[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x14, 0x09, 0x01, 0x28, 0xfd };
	static const uint8_t C_WPM_IN[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x14, 0x0c, 0x00, 0x85, 0xfd };
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_7610, sizeof(C_ID_7610));
	CHECK(G_RIG.have_caps);

	G.n = 0;
	CHECK(rig_set_value(&G_RIG, "CW Pitch", 0, 600) == 0);
	CHECK(rig_set_value(&G_RIG, "CW Pitch", 0, 250) == RIG_ERR_RANGE);
	CHECK(rig_set_value(&G_RIG, "Key Speed", 0, 20) == 0);
	CHECK(rig_set_value(&G_RIG, "Key Speed", 0, 60) == RIG_ERR_RANGE);
	for (ticks = 0; ticks < 100 && G.n < 6; ticks++)
		tick_n(1, &t);
	CHECK(sent(C_PITCH_600, sizeof(C_PITCH_600)));
	CHECK(sent(C_WPM_20, sizeof(C_WPM_20)));

	// The levels sent read back as the values set
	feed(C_PITCH_IN, sizeof(C_PITCH_IN));
	CHECK(G_RIG.st.cw_pitch.valid && G_RIG.st.cw_pitch.value == 600);
	feed(C_WPM_IN, sizeof(C_WPM_IN));
	CHECK(G_RIG.st.key_speed.valid && G_RIG.st.key_speed.value == 20);
}

//
// Addition 15: the unselected receiver's mode through RX Mode where the rig file has
// no Unselected Mode (IC-7610); the selected one through Mode Set as before
//

static void test_rx_mode(void)
{
	static const uint8_t C_ID_7610[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x19, 0x00, 0x98, 0xfd };
	static const uint8_t C_SUB_CW[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x26, 0x01, 0x03, 0x00, 0x01, 0xfd };
	static const uint8_t C_MAIN_USB[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x26, 0x00, 0x01, 0x00, 0x02, 0xfd };	/* addition 95: was 06 */
	static const uint8_t C_MAIN_USBD[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x26, 0x00, 0x01, 0x01, 0x02, 0xfd };
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_7610, sizeof(C_ID_7610));
	CHECK(G_RIG.have_caps);

	G.n = 0;
	CHECK(rig_set_mode(&G_RIG, 1, 3, 0, 1) == 0);
	CHECK(rig_set_mode(&G_RIG, 0, 1, 0, 2) == 0);
	for (ticks = 0; ticks < 100 && G.n < 6; ticks++)
		tick_n(1, &t);
	CHECK(sent(C_SUB_CW, sizeof(C_SUB_CW)));
	CHECK(sent(C_MAIN_USB, sizeof(C_MAIN_USB)));
	G.n = 0;
	CHECK(rig_set_mode(&G_RIG, 0, 1, 1, 2) == 0);
	for (ticks = 0; ticks < 100 && G.n < 6; ticks++)
		tick_n(1, &t);
	CHECK(sent(C_MAIN_USBD, sizeof(C_MAIN_USBD)));
}

//
// Addition 16: CW text and the voice TX memories (IC-7610)
//

static void test_cw_voice(void)
{
	static const uint8_t C_ID_7610[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x19, 0x00, 0x98, 0xfd };
	static const uint8_t C_CQ[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x17, 'C', 'Q', ' ', 'T', 'E', 'S', 'T', 0xfd };
	static const uint8_t C_DE[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x17, 'D', 'E', ' ', 'P', 'A', '3', 'X', 0xfd };
	static const uint8_t C_LOST[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x17, 'K', 0xfd };
	static const uint8_t C_STOP[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x17, 0xff, 0xfd };
	static const uint8_t C_T3[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x28, 0x00, 0x03, 0xfd };
	int64_t t = 0;
	int cq;
	int de;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_7610, sizeof(C_ID_7610));
	CHECK(G_RIG.have_caps);

	// Upper case, the characters the rig cannot key dropped; two texts in order
	G.n = 0;
	CHECK(rig_send_cw(&G_RIG, "cq #test") == 0);
	CHECK(rig_send_cw(&G_RIG, "de pa3x") == 0);
	CHECK(rig_send_cw(&G_RIG, "#~") == RIG_ERR_RANGE);
	for (int i = 0; i < 100 && G.n < 2; i++)
		tick_n(1, &t);
	cq = sent_at(C_CQ, sizeof(C_CQ));
	de = sent_at(C_DE, sizeof(C_DE));
	CHECK(cq >= 0 && de > cq);

	// Stop: what has not gone out is dropped, 17 FF goes out
	G.n = 0;
	CHECK(rig_send_cw(&G_RIG, "k") == 0);
	CHECK(rig_stop_cw(&G_RIG) == 0);
	for (int i = 0; i < 100 && G.n < 1; i++)
		tick_n(1, &t);
	CHECK(sent(C_STOP, sizeof(C_STOP)));
	CHECK(!sent(C_LOST, sizeof(C_LOST)));

	// Voice TX memory T3; 9 is past the rig file's range
	G.n = 0;
	CHECK(rig_set_value(&G_RIG, "Voice TX Memory", 0, 3) == 0);
	CHECK(rig_set_value(&G_RIG, "Voice TX Memory", 0, 9) == RIG_ERR_RANGE);
	for (int i = 0; i < 100 && G.n < 1; i++)
		tick_n(1, &t);
	CHECK(sent(C_T3, sizeof(C_T3)));
}

//
// Addition 17: the VOX levels decoded and settable, read once at start-up (IC-7610)
//

static void test_vox_levels(void)
{
	static const uint8_t C_ID_7610[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x19, 0x00, 0x98, 0xfd };
	static const uint8_t C_GET_VOX[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x14, 0x16, 0xfd };
	static const uint8_t C_GET_ANTI[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x14, 0x17, 0xfd };
	static const uint8_t C_VOX_IN[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x14, 0x16, 0x01, 0x28, 0xfd };
	static const uint8_t C_SET_ANTI[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x14, 0x17, 0x00, 0x64, 0xfd };
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_7610, sizeof(C_ID_7610));
	CHECK(G_RIG.have_caps);

	G.n = 0;
	for (ticks = 0; ticks < 600 && !sent(C_GET_ANTI, sizeof(C_GET_ANTI)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_VOX, sizeof(C_GET_VOX)));
	CHECK(sent(C_GET_ANTI, sizeof(C_GET_ANTI)));

	feed(C_VOX_IN, sizeof(C_VOX_IN));
	CHECK(G_RIG.st.vox_gain.valid && G_RIG.st.vox_gain.value == 128);

	G.n = 0;
	CHECK(rig_set_value(&G_RIG, "Anti-Vox Gain", 0, 64) == 0);
	for (ticks = 0; ticks < 100 && G.n < 2; ticks++)
		tick_n(1, &t);
	CHECK(sent(C_SET_ANTI, sizeof(C_SET_ANTI)));
}

//
// Addition 18: memory channels read, parsed with MemFormat and selected (IC-7610)
//

static void test_memories(void)
{
	static const uint8_t C_ID_7610[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x19, 0x00, 0x98, 0xfd };
	static const uint8_t C_READ_5[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x1a, 0x00, 0x00, 0x05, 0xfd };
	static const uint8_t C_MEM_5[] = {
		0xfe, 0xfe, 0xe1, 0x98, 0x1a, 0x00, 0x00, 0x05,
		0x00,					/* scan */
		0x00, 0x40, 0x07, 0x07, 0x00,		/* 7.074000 MHz */
		0x01, 0x02, 0x10,			/* USB, FIL2, data 1 / tone off */
		0x00, 0x08, 0x85, 0x00, 0x08, 0x85,	/* tone, TSQL 88.5 */
		'F', 'T', '8', ' ', '4', '0', 'M', ' ', ' ', ' ',
		0xfd
	};
	static const uint8_t C_MEM_6_EMPTY[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x1a, 0x00, 0x00, 0x06, 0xff, 0xfd };
	static const uint8_t C_SELECT_5[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x08, 0x00, 0x05, 0xfd };
	static const uint8_t C_MODE_IN[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x08, 0x00, 0x05, 0xfd };
	struct radio_memory m;
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_7610, sizeof(C_ID_7610));
	CHECK(G_RIG.have_caps);

	// The rig file: 101 channels from 1, nine fields, the name 10 characters at 18
	CHECK(G_RIG.def.memories == 101 && G_RIG.def.mem_start == 1);
	CHECK(G_RIG.def.n_memfmt == 9);
	CHECK(G_RIG.def.memfmt[8].spec == 'z' && G_RIG.def.memfmt[8].pos == 18 && G_RIG.def.memfmt[8].len == 10);

	// Read: the channel goes with the get; out of range refused
	G.n = 0;
	CHECK(rig_read_memory(&G_RIG, 5) == 0);
	CHECK(rig_read_memory(&G_RIG, 0) == RIG_ERR_RANGE);
	CHECK(rig_read_memory(&G_RIG, 102) == RIG_ERR_RANGE);
	for (ticks = 0; ticks < 600 && !sent(C_READ_5, sizeof(C_READ_5)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_READ_5, sizeof(C_READ_5)));

	// The answer, field by field; an empty channel
	CHECK(!rig_get_memory(&G_RIG, 5, &m));
	feed(C_MEM_5, sizeof(C_MEM_5));
	CHECK(rig_get_memory(&G_RIG, 5, &m));
	CHECK(m.valid && !m.empty && m.channel == 5);
	CHECK(m.freq_hz == 7074000);
	CHECK(m.mode_reg == 1 && m.filter == 2 && m.data == 1);
	CHECK(strcmp(m.name, "FT8 40M") == 0);
	feed(C_MEM_6_EMPTY, sizeof(C_MEM_6_EMPTY));
	CHECK(rig_get_memory(&G_RIG, 6, &m) && m.empty && m.channel == 6);

	// Select: Memory Mode with the channel; the rig's answer is the selected channel
	G.n = 0;
	CHECK(rig_select_memory(&G_RIG, 5) == 0);
	CHECK(rig_select_memory(&G_RIG, 102) == RIG_ERR_RANGE);
	for (ticks = 0; ticks < 100 && G.n < 1; ticks++)
		tick_n(1, &t);
	CHECK(sent(C_SELECT_5, sizeof(C_SELECT_5)));
	feed(C_MODE_IN, sizeof(C_MODE_IN));
	CHECK(G_RIG.st.mem_channel.valid && G_RIG.st.mem_channel.value == 5);
}

//
// Addition 19: Memory Write / to VFO / Clear after the select, in order, once (IC-7610)
//

static void test_memory_actions(void)
{
	static const uint8_t C_ID_7610[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x19, 0x00, 0x98, 0xfd };
	static const uint8_t C_SELECT_5[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x08, 0x00, 0x05, 0xfd };
	static const uint8_t C_WRITE[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x09, 0xfd };
	static const uint8_t C_SELECT_3[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x08, 0x00, 0x03, 0xfd };
	static const uint8_t C_TO_VFO[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x0a, 0xfd };
	static const uint8_t C_CLEAR[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x0b, 0xfd };
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_7610, sizeof(C_ID_7610));
	CHECK(G_RIG.have_caps);

	// Write: 08 00 05, then 09, once (no read-back of a write)
	G.n = 0;
	CHECK(rig_memory_action(&G_RIG, 5, "Memory Write") == 0);
	for (ticks = 0; ticks < 300; ticks++)
		tick_n(1, &t);
	CHECK(sent_at(C_SELECT_5, sizeof(C_SELECT_5)) >= 0);
	CHECK(sent_at(C_WRITE, sizeof(C_WRITE)) > sent_at(C_SELECT_5, sizeof(C_SELECT_5)));
	CHECK(count_sent(C_WRITE, sizeof(C_WRITE)) == 1);

	// To VFO and Clear the same way; not a memory action, or out of range: refused
	G.n = 0;
	CHECK(rig_memory_action(&G_RIG, 3, "Memory to VFO") == 0);
	CHECK(rig_memory_action(&G_RIG, 3, "Memory Clear") == 0);
	CHECK(rig_memory_action(&G_RIG, 3, "AF Gain") == RIG_ERR_UNSUPPORTED);
	CHECK(rig_memory_action(&G_RIG, 102, "Memory Clear") == RIG_ERR_RANGE);
	for (ticks = 0; ticks < 300; ticks++)
		tick_n(1, &t);
	CHECK(sent_at(C_TO_VFO, sizeof(C_TO_VFO)) > sent_at(C_SELECT_3, sizeof(C_SELECT_3)));
	CHECK(sent_at(C_CLEAR, sizeof(C_CLEAR)) > sent_at(C_TO_VFO, sizeof(C_TO_VFO)));
	CHECK(count_sent(C_TO_VFO, sizeof(C_TO_VFO)) == 1 && count_sent(C_CLEAR, sizeof(C_CLEAR)) == 1);
}

//
// Addition 20: scope during TX; the fixed edge ranges from the rig file, an edge read,
// decoded and set (IC-7610)
//

static void test_fixed_edges(void)
{
	static const uint8_t C_ID_7610[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x19, 0x00, 0x98, 0xfd };
	static const uint8_t C_GET_TX[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x1b, 0xfd };
	static const uint8_t C_SET_TX[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x1b, 0x01, 0xfd };
	static const uint8_t C_TX_IN[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x27, 0x1b, 0x01, 0xfd };
	static const uint8_t C_READ_6_2[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x1e, 0x06, 0x02, 0xfd };
	static const uint8_t C_EDGE_6_2[] = {
		0xfe, 0xfe, 0xe1, 0x98, 0x27, 0x1e, 0x06, 0x02,
		0x00, 0x00, 0x00, 0x14, 0x00,	/* 14.000 MHz */
		0x00, 0x00, 0x05, 0x14, 0x00,	/* 14.050 MHz */
		0xfd
	};
	static const uint8_t C_SET_6_1[] = {
		0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x1e, 0x06, 0x01,
		0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00, 0x35, 0x14, 0x00, 0xfd
	};
	static const uint8_t C_READ_6_1[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x27, 0x1e, 0x06, 0x01, 0xfd };
	const struct rig_def *def = &G_RIG.def;
	struct radio_scope_edge e;
	uint64_t low;
	uint64_t high;
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_7610, sizeof(C_ID_7610));
	CHECK(G_RIG.have_caps);

	// Ranges: 1.6, 2, 6, 8, 11, 15, 20, 22, 26, 30, 45, 60 MHz
	CHECK(def->n_edge_ranges == 12);
	CHECK(def->edge_top_hz[0] == 1600000 && def->edge_top_hz[11] == 60000000);
	CHECK(rigfile_edge_range(def, 1006000) == 1);
	CHECK(rigfile_edge_range(def, 14000000) == 6);
	CHECK(rigfile_edge_range(def, 70000000) == 0);
	CHECK(rigfile_edge_range_hz(def, 6, &low, &high) && low == 11000000 && high == 15000000);
	CHECK(rigfile_edge_range_hz(def, 1, &low, &high) && low == 30000 && high == 1600000);
	CHECK(!rigfile_edge_range_hz(def, 13, &low, &high));

	// Scope during TX read at start-up, set, decoded
	G.n = 0;
	for (ticks = 0; ticks < 600 && !sent(C_GET_TX, sizeof(C_GET_TX)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_TX, sizeof(C_GET_TX)));
	G.n = 0;
	CHECK(rig_set_value(&G_RIG, "Scope During TX", 0, 1) == 0);
	for (ticks = 0; ticks < 100 && G.n < 1; ticks++)
		tick_n(1, &t);
	CHECK(sent(C_SET_TX, sizeof(C_SET_TX)));
	feed(C_TX_IN, sizeof(C_TX_IN));
	CHECK(G_RIG.st.scope_during_tx.valid && G_RIG.st.scope_during_tx.value == 1);

	// An edge read with its range and edge, its answer decoded
	G.n = 0;
	CHECK(rig_read_fixed_edge(&G_RIG, 6, 2) == 0);
	CHECK(rig_read_fixed_edge(&G_RIG, 13, 1) == RIG_ERR_RANGE);
	CHECK(rig_read_fixed_edge(&G_RIG, 6, 5) == RIG_ERR_RANGE);
	for (ticks = 0; ticks < 600 && !sent(C_READ_6_2, sizeof(C_READ_6_2)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_READ_6_2, sizeof(C_READ_6_2)));
	CHECK(!rig_get_fixed_edge(&G_RIG, 6, 2, &e));
	feed(C_EDGE_6_2, sizeof(C_EDGE_6_2));
	CHECK(rig_get_fixed_edge(&G_RIG, 6, 2, &e) && e.low_hz == 14000000 && e.high_hz == 14050000);

	// Set: inside its range only, low below high; read back with its argument
	G.n = 0;
	CHECK(rig_set_fixed_edge(&G_RIG, 6, 1, 14000000, 14350000) == 0);
	CHECK(rig_set_fixed_edge(&G_RIG, 6, 1, 10000000, 14350000) == RIG_ERR_RANGE);
	CHECK(rig_set_fixed_edge(&G_RIG, 6, 1, 14350000, 14000000) == RIG_ERR_RANGE);
	for (ticks = 0; ticks < 600 && !sent(C_READ_6_1, sizeof(C_READ_6_1)); ticks++)
		tick_n(1, &t);
	CHECK(sent_at(C_SET_6_1, sizeof(C_SET_6_1)) >= 0);
	CHECK(sent_at(C_READ_6_1, sizeof(C_READ_6_1)) > sent_at(C_SET_6_1, sizeof(C_SET_6_1)));
}

static void test_controls(void)
{
	static const uint8_t C_F7076[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x25, 0x00, 0x00, 0x60, 0x07, 0x07, 0x00, 0xfd };
	static const uint8_t C_F7074[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x25, 0x00, 0x00, 0x40, 0x07, 0x07, 0x00, 0xfd };
	static const uint8_t C_FGET[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x25, 0x00, 0xfd };
	static const uint8_t C_USB[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x26, 0x00, 0x01, 0x00, 0x02, 0xfd };
	static const uint8_t C_AGC2[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x16, 0x12, 0x02, 0xfd };
	static const uint8_t C_RFG[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x14, 0x02, 0x01, 0x28, 0xfd };
	static const uint8_t C_SPAN[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x27, 0x15, 0x00, 0x00, 0x50, 0x02, 0x00, 0x00, 0xfd };
	static const uint8_t C_SMODE[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x27, 0x14, 0x00, 0x01, 0xfd };
	static const uint8_t C_PRE[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x16, 0x02, 0x01, 0xfd };
	static const uint8_t C_AGC_GET[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x16, 0x12, 0xfd };
	static const uint8_t C_SPAN_GET[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x27, 0x15, 0x00, 0xfd };
	static const uint8_t C_PTT_ON[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x1c, 0x00, 0x01, 0xfd };
	static const uint8_t C_PTT_OFF[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x1c, 0x00, 0x00, 0xfd };
	static const uint8_t C_PTT_GET[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x1c, 0x00, 0xfd };
	static const uint8_t C_TUNE[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x1c, 0x01, 0x02, 0xfd };
	static const uint8_t C_ID_REPLY[] = { 0xfe, 0xfe, 0xe1, 0x61, 0x19, 0x00, 0x61, 0xfd };
	int64_t t = 0;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	feed(C_ID_REPLY, sizeof(C_ID_REPLY));
	CHECK(G_RIG.have_caps);

	// Start-up reads for AGC and scope span (additions 5 and 6)
	drain(&t);
	CHECK(sent_bytes(C_AGC_GET, sizeof(C_AGC_GET)));
	CHECK(sent_bytes(C_SPAN_GET, sizeof(C_SPAN_GET)));

	// Three quick sets before a tick: only the last is sent (addUnique); model updated at once
	G.n = 0;
	CHECK(rig_set_freq(&G_RIG, 0, 7074000) == 0);
	CHECK(rig_set_freq(&G_RIG, 0, 7075000) == 0);
	CHECK(rig_set_freq(&G_RIG, 0, 7076000) == 0);
	CHECK(G_RIG.st.rx[0].freq_hz[0] == 7076000);
	drain(&t);
	CHECK(sent_bytes(C_F7076, sizeof(C_F7076)));
	CHECK(!sent_bytes(C_F7074, sizeof(C_F7074)));
	CHECK(sent_bytes(C_FGET, sizeof(C_FGET)));

	// Tuning with floor zeros (wfview niceTS default)
	CHECK(rig_round_frequency(7076000, 3, 1000) == 7079000);
	CHECK(rig_round_frequency(7076500, -1, 1000) == 7076000);
	CHECK(rig_round_frequency(7076500, -2, 1000) == 7075000);
	CHECK(rig_round_frequency(7076500, 1, 1000) == 7077000);
	CHECK(rig_round_frequency(500, -3, 1000) == 0);
	CHECK(rig_tune(&G_RIG, 0, -2, 1000) == 0);
	CHECK(G_RIG.st.rx[0].freq_hz[0] == 7074000);

	// Mode USB (num 1 -> reg 1), data 0, filter 2
	G.n = 0;
	CHECK(rig_set_mode(&G_RIG, 0, 1, 0, 2) == 0);
	CHECK(rig_set_mode(&G_RIG, 0, 42, 0, 2) == RIG_ERR_RANGE);
	drain(&t);
	CHECK(sent_bytes(C_USB, sizeof(C_USB)));

	// AGC (bcd uchar, range 1..3), RF gain (bcdEncodeInt), preamp
	G.n = 0;
	CHECK(rig_set_value(&G_RIG, "AGC Status", 0, 2) == 0);
	CHECK(rig_set_value(&G_RIG, "AGC Status", 0, 5) == RIG_ERR_RANGE);
	CHECK(rig_set_value(&G_RIG, "RF Gain", 0, 128) == 0);
	CHECK(rig_set_value(&G_RIG, "Preamp Status", 0, 1) == 0);
	CHECK(rig_set_value(&G_RIG, "No Such Command", 0, 1) == RIG_ERR_UNSUPPORTED);
	CHECK(rig_set_value(&G_RIG, "Attenuator Status", 0, 1) == RIG_ERR_RANGE);
	CHECK(rig_set_value(&G_RIG, "Attenuator Status", 0, 20) == 0);
	CHECK(rig_set_value(&G_RIG, "Attenuator Status", 0, 0) == 0);
	CHECK(rig_set_value(&G_RIG, "Preamp Status", 0, 2) == RIG_ERR_RANGE);
	drain(&t);
	CHECK(sent_bytes(C_AGC2, sizeof(C_AGC2)));
	CHECK(sent_bytes(C_RFG, sizeof(C_RFG)));
	CHECK(sent_bytes(C_PRE, sizeof(C_PRE)));
	CHECK(sent_bytes(C_AGC_GET, sizeof(C_AGC_GET)));

	// Scope: span from the rig file list only, mode fixed
	G.n = 0;
	CHECK(rig_set_span(&G_RIG, 0, 25000) == 0);
	CHECK(rig_set_span(&G_RIG, 0, 7000) == RIG_ERR_RANGE);
	CHECK(rig_set_value(&G_RIG, "Scope Mode", 0, 1) == 0);
	drain(&t);
	CHECK(sent_bytes(C_SPAN, sizeof(C_SPAN)));
	CHECK(sent_bytes(C_SMODE, sizeof(C_SMODE)));
	CHECK(sent_bytes(C_SPAN_GET, sizeof(C_SPAN_GET)));

	// Filter width (2026-11-18): Hz to the rig's index for the mode: 2400 Hz in USB is 28,
	// 300 Hz is 5; in AM 6000 Hz is 29
	{
		static const uint8_t C_FW2400[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x1a, 0x03, 0x28, 0xfd };
		static const uint8_t C_FW300[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x1a, 0x03, 0x05, 0xfd };
		static const uint8_t C_FW6000[] = { 0xfe, 0xfe, 0x61, 0xe1, 0x1a, 0x03, 0x29, 0xfd };

		G.n = 0;
		G_RIG.st.rx[0].mode[0].valid = true;
		snprintf(G_RIG.st.rx[0].mode[0].name, sizeof(G_RIG.st.rx[0].mode[0].name), "%s", "USB");
		CHECK(rig_set_value(&G_RIG, "Filter Width", 0, 2400) == 0);
		drain(&t);	/* a second set of the same command would replace the first */
		CHECK(rig_set_value(&G_RIG, "Filter Width", 0, 300) == 0);
		drain(&t);
		CHECK(sent_bytes(C_FW2400, sizeof(C_FW2400)));
		CHECK(sent_bytes(C_FW300, sizeof(C_FW300)));
		G.n = 0;
		snprintf(G_RIG.st.rx[0].mode[0].name, sizeof(G_RIG.st.rx[0].mode[0].name), "%s", "AM");
		CHECK(rig_set_value(&G_RIG, "Filter Width", 0, 6000) == 0);
		drain(&t);
		CHECK(sent_bytes(C_FW6000, sizeof(C_FW6000)));
	}

	// PTT (1C 00, Immediate, not unique) and ATU tune (1C 01 02)
	G.n = 0;
	CHECK(rig_has_ptt(&G_RIG));
	CHECK(rig_ptt(&G_RIG, true) == 0);
	CHECK(rig_set_value(&G_RIG, "Tuner/ATU Status", 0, 2) == 0);
	CHECK(rig_set_value(&G_RIG, "Tuner/ATU Status", 0, 3) == RIG_ERR_RANGE);
	drain(&t);
	CHECK(sent_bytes(C_PTT_ON, sizeof(C_PTT_ON)));
	CHECK(sent_bytes(C_TUNE, sizeof(C_TUNE)));
	CHECK(sent_bytes(C_PTT_GET, sizeof(C_PTT_GET)));

	// PTT off straight out, without a tick
	G.n = 0;
	CHECK(rig_ptt_off_now(&G_RIG) == 0);
	CHECK(G.n == 1 && sent_bytes(C_PTT_OFF, sizeof(C_PTT_OFF)));
}

//
// Addition 22: repeater tone, TSQL and tone frequency per receiver, read at start-up,
// set in tenths of a Hz (IC-7610)
//

static void test_tone(void)
{
	static const uint8_t C_ID_7610[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x19, 0x00, 0x98, 0xfd };
	static const uint8_t C_GET_TONE_SUB[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x29, 0x01, 0x16, 0x42, 0xfd };
	static const uint8_t C_GET_FREQ_MAIN[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x29, 0x00, 0x1b, 0x00, 0xfd };
	static const uint8_t C_TSQL_SUB[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x29, 0x01, 0x16, 0x43, 0x01, 0xfd };
	static const uint8_t C_FREQ_MAIN[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x29, 0x00, 0x1b, 0x00, 0x00, 0x08, 0x85, 0xfd };
	static const uint8_t C_SET_FREQ_SUB[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x29, 0x01, 0x1b, 0x00, 0x00, 0x25, 0x41, 0xfd };
	static const uint8_t C_SET_TONE_MAIN[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x29, 0x00, 0x16, 0x42, 0x01, 0xfd };
	static const uint8_t C_TSQLF_SUB[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x29, 0x01, 0x1b, 0x01, 0x00, 0x10, 0x00, 0xfd };
	static const uint8_t C_SET_TSQLF_MAIN[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x29, 0x00, 0x1b, 0x01, 0x00, 0x06, 0x70, 0xfd };
	const struct radio_state *st = &G_RIG.st;
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_7610, sizeof(C_ID_7610));
	CHECK(G_RIG.have_caps && st->receivers == 2);

	G.n = 0;
	for (ticks = 0; ticks < 600 && !sent(C_GET_FREQ_MAIN, sizeof(C_GET_FREQ_MAIN)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_FREQ_MAIN, sizeof(C_GET_FREQ_MAIN)));
	for (ticks = 0; ticks < 600 && !sent(C_GET_TONE_SUB, sizeof(C_GET_TONE_SUB)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_TONE_SUB, sizeof(C_GET_TONE_SUB)));

	feed(C_TSQL_SUB, sizeof(C_TSQL_SUB));
	CHECK(st->rx[1].tsql.valid && st->rx[1].tsql.value == 1);
	CHECK(!st->rx[0].tsql.valid);
	feed(C_FREQ_MAIN, sizeof(C_FREQ_MAIN));
	CHECK(st->rx[0].tone_freq.valid && st->rx[0].tone_freq.value == 885);
	feed(C_TSQLF_SUB, sizeof(C_TSQLF_SUB));
	CHECK(st->rx[1].tsql_freq.valid && st->rx[1].tsql_freq.value == 1000);
	CHECK(!st->rx[1].tone_freq.valid);

	G.n = 0;
	CHECK(rig_set_value(&G_RIG, "Tone Frequency", 1, 2541) == 0);
	CHECK(rig_set_value(&G_RIG, "Tone Frequency", 1, 669) == RIG_ERR_RANGE);
	CHECK(rig_set_value(&G_RIG, "Tone Frequency", 1, 2542) == RIG_ERR_RANGE);
	CHECK(rig_set_value(&G_RIG, "Repeater Tone", 0, 1) == 0);
	CHECK(rig_set_value(&G_RIG, "TSQL Frequency", 0, 670) == 0);
	for (ticks = 0; ticks < 100 && G.n < 6; ticks++)
		tick_n(1, &t);
	CHECK(sent(C_SET_FREQ_SUB, sizeof(C_SET_FREQ_SUB)));
	CHECK(sent(C_SET_TONE_MAIN, sizeof(C_SET_TONE_MAIN)));
	CHECK(sent(C_SET_TSQLF_MAIN, sizeof(C_SET_TSQLF_MAIN)));
}

//
// Addition 31: the CI-V trace, sent and received frames in hex; nothing when off
//

static void test_trace(void)
{
	static const uint8_t C_ID_7610[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x19, 0x00, 0x98, 0xfd };
	FILE *f = tmpfile();
	char line[256];
	bool got_in = false;
	bool got_out = false;
	int64_t t = 0;
	long before;

	CHECK(f != NULL);
	if (f == NULL)
		return;
	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	rig_set_trace(&G_RIG, f);
	tick_n(3, &t);
	feed(C_ID_7610, sizeof(C_ID_7610));
	tick_n(3, &t);
	rewind(f);
	while (fgets(line, sizeof(line), f) != NULL) {
		if (strcmp(line, "civ < fe fe e1 98 19 00 98 fd\n") == 0)
			got_in = true;
		if (strncmp(line, "civ > fe fe ", 12) == 0)
			got_out = true;
	}
	CHECK(got_in && got_out);

	// Off: nothing more written
	rig_set_trace(&G_RIG, NULL);
	fseek(f, 0, SEEK_END);
	before = ftell(f);
	tick_n(3, &t);
	feed(C_ID_7610, sizeof(C_ID_7610));
	fseek(f, 0, SEEK_END);
	CHECK(ftell(f) == before);
	fclose(f);
}

//
// Addition 25: a value no rig file polls (Manual Notch, SUB) is read again on idle
// ticks, so a change made on the rig shows within seconds (IC-7610)
//

static void test_slow_poll(void)
{
	static const uint8_t C_ID_7610[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x19, 0x00, 0x98, 0xfd };
	static const uint8_t C_GET_NOTCH_SUB[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x29, 0x01, 0x16, 0x48, 0xfd };
	static const uint8_t C_NOTCH_SUB_ON[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x29, 0x01, 0x16, 0x48, 0x01, 0xfd };
	int64_t t = 0;
	int ticks;
	int first;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_7610, sizeof(C_ID_7610));
	CHECK(G_RIG.have_caps && G_RIG.n_slow > 20);

	// The start-up read
	G.n = 0;
	for (ticks = 0; ticks < 600 && !sent(C_GET_NOTCH_SUB, sizeof(C_GET_NOTCH_SUB)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_NOTCH_SUB, sizeof(C_GET_NOTCH_SUB)));
	first = ticks;

	// Read again: twice within 20 s of ticks, a full turn well under ten seconds
	for (int turn = 0; turn < 2; turn++) {
		G.n = 0;
		tick_n(1, &t);
		for (ticks = 0; ticks < 800 && !sent(C_GET_NOTCH_SUB, sizeof(C_GET_NOTCH_SUB)); ticks++)
			tick_n(1, &t);
		CHECK(sent(C_GET_NOTCH_SUB, sizeof(C_GET_NOTCH_SUB)));
		CHECK(ticks < 400 && first < 600);
	}

	// The notch switched on at the rig: shown from the answer
	feed(C_NOTCH_SUB_ON, sizeof(C_NOTCH_SUB_ON));
	CHECK(G_RIG.st.rx[1].manual_notch.valid && G_RIG.st.rx[1].manual_notch.value == 1);

	// Addition 30: Vd read on idle ticks too, in volts from the rig file's table
	{
		static const uint8_t C_GET_VD[] = { 0xfe, 0xfe, 0x98, 0xe1, 0x15, 0x15, 0xfd };
		static const uint8_t C_VD_185[] = { 0xfe, 0xfe, 0xe1, 0x98, 0x15, 0x15, 0x01, 0x85, 0xfd };

		G.n = 0;
		for (ticks = 0; ticks < 800 && !sent(C_GET_VD, sizeof(C_GET_VD)); ticks++)
			tick_n(1, &t);
		CHECK(sent(C_GET_VD, sizeof(C_GET_VD)));
		feed(C_VD_185, sizeof(C_VD_185));
		CHECK(G_RIG.st.meter[RADIO_METER_VD].valid && fabs(G_RIG.st.meter[RADIO_METER_VD].cal - 13.8) < 0.05);
	}
}

//
// Addition 27: the band exchange (IC-9700, two receivers, no Command29): the other band
// selected, read into rx[1] and selected back, each step after the rig's answer; the
// queue waits; unasked frequency frames dropped; a band change swaps; not in TX
//

static void feed_at(const uint8_t *f, size_t len, int64_t t)
{
	rig_input(&G_RIG, f, len, t);
}

static bool last_is(const uint8_t *f, size_t len)
{
	return G.n > 0 && G.n <= C_MAX_OUT && G.len[G.n - 1] == len && memcmp(G.f[G.n - 1], f, len) == 0;
}

// Tick until the last frame sent is f (at most n ticks): the ticks it took, -1 never
static int tick_until(const uint8_t *f, size_t len, int n, int64_t *t)
{
	for (int i = 0; i < n; i++) {
		tick_n(1, t);
		if (last_is(f, len))
			return i;
	}
	return -1;
}

static void test_band_exchange(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_MAIN_SELECTED[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x07, 0xd2, 0x00, 0xfd };
	static const uint8_t C_SUB_SELECTED[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x07, 0xd2, 0x01, 0xfd };
	static const uint8_t C_SEL_MAIN[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x07, 0xd0, 0xfd };
	static const uint8_t C_SEL_SUB[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x07, 0xd1, 0xfd };
	static const uint8_t C_GET_BAND[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x07, 0xd2, 0xfd };
	static const uint8_t C_GET_FREQ[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x03, 0xfd };	/* addition 35: Freq Get */
	static const uint8_t C_GET_MODE[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x04, 0xfd };	/* Mode Get */
	static const uint8_t C_ACK[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0xfb, 0xfd };
	static const uint8_t C_FREQ_MAIN[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x25, 0x00, 0x00, 0x00, 0x30, 0x44, 0x01, 0xfd };
	static const uint8_t C_FREQ_SUB[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x03, 0x00, 0x00, 0x00, 0x35, 0x04, 0xfd };
	static const uint8_t C_FREQ_SUB2[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x03, 0x00, 0x00, 0x10, 0x35, 0x04, 0xfd };
	static const uint8_t C_BCAST_SUB[] = { 0xfe, 0xfe, 0x00, 0xa2, 0x00, 0x00, 0x00, 0x20, 0x35, 0x04, 0xfd };
	static const uint8_t C_MODE_SUB[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x04, 0x05, 0x01, 0xfd };
	static const uint8_t C_BCAST_FREQ[] = { 0xfe, 0xfe, 0x00, 0xa2, 0x00, 0x00, 0x00, 0x00, 0x35, 0x04, 0xfd };
	static const uint8_t C_TX_ON[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x1c, 0x00, 0x01, 0xfd };
	static const uint8_t C_TX_OFF[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x1c, 0x00, 0x00, 0xfd };
	const struct radio_state *st = &G_RIG.st;
	int64_t t = 0;
	size_t n0;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed_at(C_ID_9700, sizeof(C_ID_9700), t);
	CHECK(G_RIG.have_caps && st->receivers == 2 && rig_band_exchange_active(&G_RIG));
	CHECK(st->rx_absolute);	/* addition 35: rx[0] MAIN (25 / 26), rx[1] SUB */
	feed_at(C_MAIN_SELECTED, sizeof(C_MAIN_SELECTED), t);
	feed_at(C_FREQ_MAIN, sizeof(C_FREQ_MAIN), t);
	CHECK(st->rx[0].freq_valid[0] && st->rx[0].freq_hz[0] == 144300000u);

	// The start-up reads first, then SUB selected for the exchange
	G.n = 0;
	CHECK(tick_until(C_SEL_SUB, sizeof(C_SEL_SUB), 800, &t) >= 0);

	// Waiting for the ack: nothing else goes out; a broadcast of the SUB frequency
	// (selected for the moment) does not land on MAIN
	n0 = G.n;
	tick_n(5, &t);
	CHECK(G.n == n0);
	feed_at(C_BCAST_FREQ, sizeof(C_BCAST_FREQ), t);
	CHECK(st->rx[0].freq_hz[0] == 144300000u);

	// Ack: the band checked (addition 32), then the frequency read, its answer into rx[1];
	// then the mode; then MAIN again
	feed_at(C_ACK, sizeof(C_ACK), t);
	CHECK(last_is(C_GET_BAND, sizeof(C_GET_BAND)));
	feed_at(C_SUB_SELECTED, sizeof(C_SUB_SELECTED), t);
	CHECK(st->rx_selected.valid && st->rx_selected.value == 0);	/* the check, not a band change */
	CHECK(last_is(C_GET_FREQ, sizeof(C_GET_FREQ)));
	feed_at(C_FREQ_SUB, sizeof(C_FREQ_SUB), t);
	CHECK(st->rx[1].freq_valid[0] && st->rx[1].freq_hz[0] == 435000000u);
	CHECK(st->rx[0].freq_hz[0] == 144300000u);
	CHECK(last_is(C_GET_MODE, sizeof(C_GET_MODE)));
	feed_at(C_MODE_SUB, sizeof(C_MODE_SUB), t);
	CHECK(st->rx[1].mode[0].valid && st->rx[1].mode[0].reg == 5);
	CHECK(last_is(C_SEL_MAIN, sizeof(C_SEL_MAIN)));
	feed_at(C_ACK, sizeof(C_ACK), t);
	CHECK(G_RIG.xchg_step == 0);

	// Addition 49: SUB's band known (70 cm, band stacking register 02): from now SUB is
	// read from that register, no band selected (the rig lit SUB a moment every 3 s)
	{
		static const uint8_t C_GET_BSR_70[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x1a, 0x01, 0x02, 0x01, 0xfd };
		static const uint8_t C_BSR_70[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x1a, 0x01, 0x02, 0x01,
			0x00, 0x00, 0x10, 0x35, 0x04, 0x05, 0x01, 0x00, 0xfd };
		static const uint8_t C_FREQ_MAIN_70[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x25, 0x00, 0x00, 0x00, 0x10, 0x35, 0x04, 0xfd };
		static const uint8_t C_FREQ_MAIN_2M[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x25, 0x00, 0x00, 0x00, 0x30, 0x44, 0x01, 0xfd };
		static const uint8_t C_GET_BSR_2M[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x1a, 0x01, 0x01, 0x01, 0xfd };

		G.n = 0;
		CHECK(tick_until(C_GET_BSR_70, sizeof(C_GET_BSR_70), 400, &t) >= 0);
		CHECK(!sent(C_SEL_SUB, sizeof(C_SEL_SUB)));
		CHECK(G_RIG.xchg_step == 6);
		feed_at(C_BSR_70, sizeof(C_BSR_70), t);
		tick_n(1, &t);
		CHECK(G_RIG.xchg_step == 0);
		CHECK(st->rx[1].freq_hz[0] == 435100000u && st->rx[1].mode[0].reg == 5);
		CHECK(!G_RIG.bstack.valid);	/* not taken for a band key's answer */

		// No answer: given up after the step time, nothing selected
		G.n = 0;
		CHECK(tick_until(C_GET_BSR_70, sizeof(C_GET_BSR_70), 400, &t) >= 0);
		tick_n(40, &t);
		CHECK(G_RIG.xchg_step == 0 && !sent(C_SEL_SUB, sizeof(C_SEL_SUB)));

		// MAIN onto SUB's band (M/S held): SUB took MAIN's band, read from 2 m's register
		feed_at(C_FREQ_MAIN_70, sizeof(C_FREQ_MAIN_70), t);
		CHECK(st->rx[0].freq_hz[0] == 435100000u && st->rx[1].freq_hz[0] == 144300000u);
		G.n = 0;
		CHECK(tick_until(C_GET_BSR_2M, sizeof(C_GET_BSR_2M), 400, &t) >= 0);
		tick_n(40, &t);

		// And back, for what follows: MAIN on 2 m, SUB on 70 cm
		feed_at(C_FREQ_MAIN_2M, sizeof(C_FREQ_MAIN_2M), t);
		CHECK(st->rx[0].freq_hz[0] == 144300000u && st->rx[1].freq_hz[0] == 435100000u);

		// Addition 51: an answer on MAIN's band (2 m register answering 144.3) is stale:
		// dropped, SUB taken as not known
		{
			static const uint8_t C_BSR_70_STALE[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x1a, 0x01, 0x02, 0x01,
				0x00, 0x00, 0x30, 0x44, 0x01, 0x05, 0x01, 0x00, 0xfd };

			G.n = 0;
			CHECK(tick_until(C_GET_BSR_70, sizeof(C_GET_BSR_70), 400, &t) >= 0);
			feed_at(C_BSR_70_STALE, sizeof(C_BSR_70_STALE), t);
			CHECK(!st->rx[1].freq_valid[0] && st->rx[1].freq_hz[0] == 435100000u);
			tick_n(1, &t);
			G_RIG.st.rx[1].freq_valid[0] = true;	/* as before, for what follows */
		}
	}

	// In TX: no exchange
	feed_at(C_TX_ON, sizeof(C_TX_ON), t);
	G.n = 0;
	CHECK(tick_until(C_SEL_SUB, sizeof(C_SEL_SUB), 400, &t) < 0);
	feed_at(C_TX_OFF, sizeof(C_TX_OFF), t);

	// SUB selected on the rig (addition 35): MAIN and SUB stay put; SUB is read as it is
	// (Freq Get / Mode Get, no band change), the rig's own knob tunes SUB
	feed_at(C_SUB_SELECTED, sizeof(C_SUB_SELECTED), t);
	CHECK(st->rx[0].freq_hz[0] == 144300000u && st->rx[1].freq_hz[0] == 435100000u);
	G.n = 0;
	CHECK(tick_until(C_GET_FREQ, sizeof(C_GET_FREQ), 400, &t) >= 0);
	CHECK(count_sent(C_SEL_SUB, sizeof(C_SEL_SUB)) == 0);
	feed_at(C_FREQ_SUB2, sizeof(C_FREQ_SUB2), t);
	CHECK(st->rx[1].freq_hz[0] == 435100000u && st->rx[0].freq_hz[0] == 144300000u);
	CHECK(last_is(C_GET_MODE, sizeof(C_GET_MODE)));
	feed_at(C_MODE_SUB, sizeof(C_MODE_SUB), t);
	CHECK(G_RIG.xchg_step == 0 && count_sent(C_SEL_MAIN, sizeof(C_SEL_MAIN)) == 0);
	feed_at(C_BCAST_SUB, sizeof(C_BCAST_SUB), t);
	CHECK(st->rx[1].freq_hz[0] == 435200000u && st->rx[0].freq_hz[0] == 144300000u);
	feed_at(C_MAIN_SELECTED, sizeof(C_MAIN_SELECTED), t);

	// Turned off: no more exchanges
	rig_set_band_exchange(&G_RIG, false);
	CHECK(!rig_band_exchange_active(&G_RIG));
	G.n = 0;
	CHECK(tick_until(C_SEL_MAIN, sizeof(C_SEL_MAIN), 400, &t) < 0);
}

//
// Addition 32: a rig that acks the band select but stays (an IC-9700, from a CI-V
// trace): the check reads the old band, the exchange selects back and is given up for
// the connection; SUB never gets MAIN's frequency
//

static void test_band_exchange_stuck(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_MAIN_SELECTED[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x07, 0xd2, 0x00, 0xfd };
	static const uint8_t C_SEL_MAIN[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x07, 0xd0, 0xfd };
	static const uint8_t C_SEL_SUB[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x07, 0xd1, 0xfd };
	static const uint8_t C_GET_BAND[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x07, 0xd2, 0xfd };
	static const uint8_t C_ACK[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0xfb, 0xfd };
	static const uint8_t C_FREQ_MAIN[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x25, 0x00, 0x00, 0x50, 0x37, 0x98, 0x12, 0xfd };
	const struct radio_state *st = &G_RIG.st;
	int64_t t = 0;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed_at(C_ID_9700, sizeof(C_ID_9700), t);
	feed_at(C_MAIN_SELECTED, sizeof(C_MAIN_SELECTED), t);
	feed_at(C_FREQ_MAIN, sizeof(C_FREQ_MAIN), t);
	G.n = 0;
	CHECK(tick_until(C_SEL_SUB, sizeof(C_SEL_SUB), 800, &t) >= 0);
	feed_at(C_ACK, sizeof(C_ACK), t);

	// The check reads MAIN, three times
	for (int i = 0; i < 3; i++) {
		CHECK(last_is(C_GET_BAND, sizeof(C_GET_BAND)));
		feed_at(C_MAIN_SELECTED, sizeof(C_MAIN_SELECTED), t);
	}

	// MAIN selected back, SUB never given MAIN's frequency, no more exchanges
	CHECK(last_is(C_SEL_MAIN, sizeof(C_SEL_MAIN)));
	feed_at(C_ACK, sizeof(C_ACK), t);
	CHECK(G_RIG.xchg_step == 0 && G_RIG.xchg_broken);
	CHECK(!st->rx[1].freq_valid[0]);
	CHECK(st->rx[0].freq_hz[0] == 1298375000u);
	G.n = 0;
	CHECK(tick_until(C_SEL_SUB, sizeof(C_SEL_SUB), 800, &t) < 0);
}

//
// Addition 33: the S meter of both receivers on a Command29 rig whose file polls MAIN's
// only (IC-785x, VFO=0)
//

static void test_smeter_both(void)
{
	static const uint8_t C_ID_785X[] = { 0xfe, 0xfe, 0xe1, 0x8e, 0x19, 0x00, 0x8e, 0xfd };
	static const uint8_t C_GET_S_SUB[] = { 0xfe, 0xfe, 0x8e, 0xe1, 0x29, 0x01, 0x15, 0x02, 0xfd };
	static const uint8_t C_S_SUB[] = { 0xfe, 0xfe, 0xe1, 0x8e, 0x29, 0x01, 0x15, 0x02, 0x01, 0x20, 0xfd };
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_785X, sizeof(C_ID_785X));
	CHECK(G_RIG.have_caps && G_RIG.st.receivers == 2);
	CHECK(G_RIG.st.rx_absolute);	/* addition 34: 25 / 26 00 and 01 are MAIN and SUB */
	G.n = 0;
	for (ticks = 0; ticks < 600 && !sent(C_GET_S_SUB, sizeof(C_GET_S_SUB)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_S_SUB, sizeof(C_GET_S_SUB)));
	feed(C_S_SUB, sizeof(C_S_SUB));
	CHECK(G_RIG.st.rx[1].s_meter.valid && G_RIG.st.rx[1].s_meter.raw == 120);

	// The rig's one S meter (the app's needle) stays MAIN's: SUB's reading is not put in
	// it (2026-12-02: the needle jumped between the two receivers)
	{
		static const uint8_t C_S_MAIN[] = { 0xfe, 0xfe, 0xe1, 0x8e, 0x29, 0x00, 0x15, 0x02, 0x00, 0x40, 0xfd };

		feed(C_S_MAIN, sizeof(C_S_MAIN));
		CHECK(G_RIG.st.meter[RADIO_METER_S].valid && G_RIG.st.meter[RADIO_METER_S].raw == 40);
		CHECK(G_RIG.st.rx[0].s_meter.raw == 40);
		feed(C_S_SUB, sizeof(C_S_SUB));
		CHECK(G_RIG.st.meter[RADIO_METER_S].raw == 40);
		CHECK(G_RIG.st.rx[1].s_meter.raw == 120);
	}
}

//
// MW goes in VFO mode (2026-12-12, IC-9700 trace): 08 ch, 07, 09. The IC-7110's file lost
// its VFO Mode (07, set) when it was rebuilt on wfview's base (2026-12-19), and MW went 08,
// 09: the rig in memory mode on the channel, the write failed (2026-12-22). Every rig with
// Memory Write sends the 07 between
//

static void test_mw_vfo_mode(void)
{
	static const struct { const char *name; uint8_t addr; } C_RIGS[] = {
		{ "IC-705", 0xa4 }, { "IC-9700", 0xa2 }, { "IC-7110", 0xba }, { "IC-7300", 0x94 },
	};

	for (size_t k = 0; k < sizeof(C_RIGS) / sizeof(C_RIGS[0]); k++) {
		const uint8_t id[] = { 0xfe, 0xfe, 0xe1, C_RIGS[k].addr, 0x19, 0x00, C_RIGS[k].addr, 0xfd };
		int64_t t = 0;
		int order = 0;	/* 1: 08 00 05 seen, 2: then 07, 3: then 09 */

		memset(&G, 0, sizeof(G));
		rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
		tick_n(3, &t);
		feed(id, sizeof(id));
		tick_n(600, &t);
		G_RIG.st.rx_selected = (struct radio_value){ true, 0 };
		G.n = 0;
		CHECK(rig_memory_action(&G_RIG, 5, "Memory Write") == 0);
		tick_n(60, &t);
		for (size_t i = 0; i < G.n && i < C_MAX_OUT; i++) {
			const uint8_t *f = G.f[i];

			if (order == 0 && G.len[i] == 8 && f[4] == 0x08 && f[5] == 0x00 && f[6] == 0x05)
				order = 1;
			else if (order == 1 && G.len[i] == 6 && f[4] == 0x07)
				order = 2;
			else if (order == 2 && G.len[i] == 6 && f[4] == 0x09)
				order = 3;
		}
		if (order != 3)
			fprintf(stderr, "%s: MW not as 08 00 05, 07, 09 (step %d)\n", C_RIGS[k].name, order);
		CHECK(order == 3);
	}
}

//
// Addition 84: a channel edited in place on the IC-7110 layout (f 6, g 11, j 14, o 19, the
// second set F 53 / G 58 / J 61 / O 66, z 100): frequency, mode, tone type and TSQL set in
// both sets, the name kept; and a channel made from nothing when none is read (group, channel,
// split off, blank name)
//

// The Memory Contents write in the frames sent, -1 none
static int mem_write_frame(void)
{
	for (size_t i = 0; i < G.n && i < C_MAX_OUT; i++)
		if (G.len[i] == 6 + 115 + 1 && G.f[i][4] == 0x1a && G.f[i][5] == 0x00)
			return (int)i;
	return -1;
}

static void test_memory_edit(void)
{
	static const uint8_t C_ID_7110[] = { 0xfe, 0xfe, 0xe1, 0xba, 0x19, 0x00, 0xba, 0xfd };
	uint8_t rec[6 + 115 + 1];
	struct radio_mem_edit e;
	int64_t t = 0;
	int w;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_7110, sizeof(C_ID_7110));
	CHECK(G_RIG.have_caps);

	// Nothing read: channel 0 made from zeros, 145.500.000 FM, TSQL 88.5
	memset(&e, 0, sizeof(e));
	e.freq_hz = 145500000;
	e.mode_reg = 5;
	e.filter = 1;
	e.data = 0;
	e.tone_type = 2;
	e.tone_tenths = -1;
	e.tsql_tenths = 885;
	G.n = 0;
	CHECK(rig_write_memory_edit(&G_RIG, 0, &e) == 0);
	tick_n(10, &t);
	w = mem_write_frame();
	CHECK(w >= 0);
	if (w >= 0) {
		const uint8_t *f = G.f[w] + 6;	/* after FE FE to from 1A 00 */

		CHECK(f[0] == 0x00 && f[1] == 0x00 && f[2] == 0x00 && f[3] == 0x00 && f[4] == 0x00);
		CHECK(f[5] == 0x00 && f[6] == 0x00 && f[7] == 0x50 && f[8] == 0x45 && f[9] == 0x01);
		CHECK(f[10] == 0x05 && f[11] == 0x01 && (f[13] & 0x0f) == 2);
		CHECK(f[18] == 0x00 && f[19] == 0x08 && f[20] == 0x85);
		CHECK(f[52] == 0x00 && f[54] == 0x50 && f[57] == 0x05 && (f[60] & 0x0f) == 2 && f[66] == 0x08 && f[67] == 0x85);
		CHECK(f[99] == ' ' && f[114] == ' ');
	}

	// Channel 5 as read (14.074 USB, a name): its frequency and tone edited, its name kept
	memset(rec, 0, sizeof(rec));
	rec[0] = 0xfe; rec[1] = 0xfe; rec[2] = 0xe1; rec[3] = 0xba; rec[4] = 0x1a; rec[5] = 0x00;
	rec[6 + 3] = 0x05;
	rec[6 + 7] = 0x07; rec[6 + 8] = 0x14; rec[6 + 10] = 0x01; rec[6 + 11] = 0x01;
	memcpy(rec + 6 + 99, "PI1FAK REP      ", 16);
	rec[6 + 115] = 0xfd;
	feed(rec, sizeof(rec));
	{
		struct radio_memory m;

		CHECK(rig_get_memory(&G_RIG, 5, &m) && m.tone_type == 0 && m.duplex == 0 && m.tsql_tenths == 0);
	}
	memset(&e, 0, sizeof(e));
	e.freq_hz = 7074000;
	e.mode_reg = e.filter = e.data = -1;
	e.tone_type = 1;
	e.tone_tenths = 1000;
	e.tsql_tenths = -1;
	G.n = 0;
	CHECK(rig_write_memory_edit(&G_RIG, 5, &e) == 0);
	tick_n(10, &t);
	w = mem_write_frame();
	CHECK(w >= 0);
	if (w >= 0) {
		const uint8_t *f = G.f[w] + 6;

		CHECK(f[3] == 0x05 && f[5] == 0x00 && f[6] == 0x40 && f[7] == 0x07 && f[8] == 0x07 && f[9] == 0x00 && f[10] == 0x01);	/* 7.074.000: 00 40 07 07 00 */
		CHECK((f[13] & 0x0f) == 1 && f[15] == 0x00 && f[16] == 0x10 && f[17] == 0x00);
		CHECK(memcmp(f + 99, "PI1FAK REP      ", 16) == 0);
	}

	// Empty channel 6 with channel 5 read: made new, nothing of channel 5 in it (its name, the
	// D-STAR calls blank, the tones the 88.5 Hz default, DTCS 023)
	memset(&e, 0, sizeof(e));
	e.freq_hz = 433500000;
	e.mode_reg = 5;
	e.filter = 1;
	e.data = 0;
	e.tone_type = e.tone_tenths = e.tsql_tenths = -1;
	G.n = 0;
	CHECK(rig_write_memory_edit(&G_RIG, 6, &e) == 0);
	tick_n(10, &t);
	w = mem_write_frame();
	CHECK(w >= 0);
	if (w >= 0) {
		const uint8_t *f = G.f[w] + 6;

		CHECK(f[3] == 0x06 && f[8] == 0x33 && f[9] == 0x04 && f[10] == 0x05);
		CHECK(f[15] == 0x00 && f[16] == 0x08 && f[17] == 0x85 && f[23] == 0x23);
		CHECK(f[28] == ' ' && f[35] == ' ' && f[99] == ' ' && f[114] == ' ');
	}

	// Refused: a mode the rig does not have, a tone outside CTCSS
	memset(&e, 0, sizeof(e));
	e.filter = e.data = e.tone_type = e.tsql_tenths = -1;
	e.tone_tenths = 1000;
	e.mode_reg = 42;
	CHECK(rig_write_memory_edit(&G_RIG, 5, &e) == RIG_ERR_RANGE);
	e.mode_reg = -1;
	e.tone_tenths = 500;
	CHECK(rig_write_memory_edit(&G_RIG, 5, &e) == RIG_ERR_RANGE);
}

//
// Addition 83: a channel's name set on the IC-7110 layout (MemFormat as the IC-705: group 2,
// channel 2, ..., the name 16 characters at 100), the rest of the record unchanged; and the
// name read in full (16 characters; it was cut to 10)
//

static void test_memory_name(void)
{
	static const uint8_t C_ID_7110[] = { 0xfe, 0xfe, 0xe1, 0xba, 0x19, 0x00, 0xba, 0xfd };
	uint8_t rec[8 + 115];
	struct radio_memory m;
	int64_t t = 0;
	int found = -1;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_7110, sizeof(C_ID_7110));
	CHECK(G_RIG.have_caps);

	// Channel 5 of group 00: 14.074.000 USB, a 16-character name
	memset(rec, 0, sizeof(rec));
	rec[0] = 0xfe; rec[1] = 0xfe; rec[2] = 0xe1; rec[3] = 0xba; rec[4] = 0x1a; rec[5] = 0x00;
	rec[6 + 0] = 0x00; rec[6 + 1] = 0x00;	/* group 00 00 */
	rec[6 + 2] = 0x00; rec[6 + 3] = 0x05;	/* channel 00 05 */
	rec[6 + 5] = 0x00; rec[6 + 6] = 0x40; rec[6 + 7] = 0x07; rec[6 + 8] = 0x14; rec[6 + 9] = 0x00;
	rec[6 + 10] = 0x01;			/* USB */
	memcpy(rec + 6 + 99, "SIXTEEN CHAR NAM", 16);
	rec[6 + 115] = 0xfd;
	feed(rec, 6 + 115 + 1);
	CHECK(rig_get_memory(&G_RIG, 5, &m) && !m.empty && m.freq_hz == 14074000);
	CHECK(strcmp(m.name, "SIXTEEN CHAR NAM") == 0);

	// Renamed: 1A 00 with the same record, the new name space padded
	G.n = 0;
	CHECK(rig_write_memory_name(&G_RIG, 5, "PI1FAK REP") == 0);
	tick_n(10, &t);
	for (size_t i = 0; i < G.n && i < C_MAX_OUT && found < 0; i++)
		if (G.len[i] == 6 + 115 + 1 && G.f[i][4] == 0x1a && G.f[i][5] == 0x00)
			found = (int)i;
	CHECK(found >= 0);
	if (found >= 0) {
		const uint8_t *f = G.f[found];

		CHECK(f[2] == 0xba && f[3] == 0xe1);
		CHECK(f[6 + 3] == 0x05 && f[6 + 7] == 0x07 && f[6 + 8] == 0x14 && f[6 + 10] == 0x01);
		CHECK(memcmp(f + 6 + 99, "PI1FAK REP      ", 16) == 0);
	}

	// Refused: too long, a control character, an empty or unread channel
	CHECK(rig_write_memory_name(&G_RIG, 5, "SEVENTEEN CHARS!!") == RIG_ERR_RANGE);
	CHECK(rig_write_memory_name(&G_RIG, 5, "TAB\tNAME") == RIG_ERR_RANGE);
	CHECK(rig_write_memory_name(&G_RIG, 6, "UNREAD") == RIG_ERR_UNSUPPORTED);
}

//
// Security review 2026-12-21: a 4-byte frame (FE FE E0 FD) wrapped len - 5 in parse_frame
// and read far past the buffer; 4 and 5 bytes are now dropped or parsed safely
//

static void test_short_frames(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_FOUR[] = { 0xfe, 0xfe, 0xe0, 0xfd };
	static const uint8_t C_FIVE[] = { 0xfe, 0xfe, 0xe0, 0xa2, 0xfd };
	static const uint8_t C_FOUR_E1[] = { 0xfe, 0xfe, 0xe1, 0xfd };
	int64_t t = 0;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_FOUR, sizeof(C_FOUR));		/* before the rig is known */
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps);
	feed(C_FOUR, sizeof(C_FOUR));
	feed(C_FOUR_E1, sizeof(C_FOUR_E1));
	feed(C_FIVE, sizeof(C_FIVE));
	CHECK(G_RIG.have_caps);			/* still running, nothing taken from them */
}

//
// Addition 80: a band exchange rig (IC-9700, IC-7110) reads the selected band's S meter
// only: the other receiver's is not known (no reading kept from the last SUB read), and
// the readings during a SUB read are left out
//

static void test_smeter_xchg(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_S[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x15, 0x02, 0x01, 0x20, 0xfd };
	static const uint8_t C_S2[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x15, 0x02, 0x00, 0x40, 0xfd };
	int64_t t = 0;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps && G_RIG.st.receivers == 2 && G_RIG.xchg_capable);

	// MAIN selected: MAIN's reading, SUB's old one dropped
	G_RIG.xchg_step = 0;
	G_RIG.st.rx_selected = (struct radio_value){ true, 0 };
	G_RIG.st.rx[1].s_meter.valid = true;
	G_RIG.st.rx[1].s_meter.raw = 99;
	feed(C_S, sizeof(C_S));
	CHECK(G_RIG.st.rx[0].s_meter.valid && G_RIG.st.rx[0].s_meter.raw == 120);
	CHECK(!G_RIG.st.rx[1].s_meter.valid);
	CHECK(G_RIG.st.meter[RADIO_METER_S].raw == 120);

	// During a SUB read (SUB selected for a moment): left out, MAIN's stays
	G_RIG.xchg_step = 2;
	G_RIG.st.rx_selected = (struct radio_value){ true, 1 };
	feed(C_S2, sizeof(C_S2));
	CHECK(G_RIG.st.rx[0].s_meter.valid && G_RIG.st.rx[0].s_meter.raw == 120);
	CHECK(!G_RIG.st.rx[1].s_meter.valid);
	CHECK(G_RIG.st.meter[RADIO_METER_S].raw == 120);

	// SUB selected by the user: SUB's reading, MAIN's not known
	G_RIG.xchg_step = 0;
	feed(C_S2, sizeof(C_S2));
	CHECK(G_RIG.st.rx[1].s_meter.valid && G_RIG.st.rx[1].s_meter.raw == 40);
	CHECK(!G_RIG.st.rx[0].s_meter.valid);
	CHECK(G_RIG.st.meter[RADIO_METER_S].raw == 40);
}

//
// Addition 82: the squelch status polled for each receiver (IC-785x: 15 01 with 29 00 /
// 29 01) and kept per receiver; on a band exchange rig (IC-9700) the selected band's only
//

static void test_sql_status(void)
{
	static const uint8_t C_ID_785X[] = { 0xfe, 0xfe, 0xe1, 0x8e, 0x19, 0x00, 0x8e, 0xfd };
	static const uint8_t C_GET_MAIN[] = { 0xfe, 0xfe, 0x8e, 0xe1, 0x29, 0x00, 0x15, 0x01, 0xfd };
	static const uint8_t C_GET_SUB[] = { 0xfe, 0xfe, 0x8e, 0xe1, 0x29, 0x01, 0x15, 0x01, 0xfd };
	static const uint8_t C_SUB_OPEN[] = { 0xfe, 0xfe, 0xe1, 0x8e, 0x29, 0x01, 0x15, 0x01, 0x01, 0xfd };
	static const uint8_t C_MAIN_SHUT[] = { 0xfe, 0xfe, 0xe1, 0x8e, 0x29, 0x00, 0x15, 0x01, 0x00, 0xfd };
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_OPEN_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x15, 0x01, 0x01, 0xfd };
	int64_t t = 0;
	int ticks;
	bool got_main = false;
	bool got_sub = false;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_785X, sizeof(C_ID_785X));
	CHECK(G_RIG.have_caps && G_RIG.st.receivers == 2);
	tick_n(600, &t);	/* the start-up reads */
	for (ticks = 0; ticks < 100 && !(got_main && got_sub); ticks++) {
		G.n = 0;
		tick_n(1, &t);
		got_main = got_main || sent(C_GET_MAIN, sizeof(C_GET_MAIN));
		got_sub = got_sub || sent(C_GET_SUB, sizeof(C_GET_SUB));
	}
	CHECK(got_main && got_sub && ticks <= 50);	/* its own slot: both read within about two rounds */
	feed(C_SUB_OPEN, sizeof(C_SUB_OPEN));
	feed(C_MAIN_SHUT, sizeof(C_MAIN_SHUT));
	CHECK(G_RIG.st.rx[1].sql_open.valid && G_RIG.st.rx[1].sql_open.value == 1);
	CHECK(G_RIG.st.rx[0].sql_open.valid && G_RIG.st.rx[0].sql_open.value == 0);

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.xchg_capable);
	G_RIG.xchg_step = 0;
	G_RIG.st.rx_selected = (struct radio_value){ true, 0 };
	G_RIG.st.rx[1].sql_open = (struct radio_value){ true, 1 };	/* from before */
	feed(C_OPEN_9700, sizeof(C_OPEN_9700));
	CHECK(G_RIG.st.rx[0].sql_open.valid && G_RIG.st.rx[0].sql_open.value == 1);
	CHECK(!G_RIG.st.rx[1].sql_open.valid);

	// rig_rx_busy: SUB open, then both shut, then nothing known (busy, as before)
	{
		struct radio_state bs;

		memset(&bs, 0, sizeof(bs));
		bs.receivers = 2;
		CHECK(rig_rx_busy(&bs));
		bs.rx[0].sql_open = (struct radio_value){ true, 0 };
		bs.rx[1].sql_open = (struct radio_value){ true, 1 };
		CHECK(rig_rx_busy(&bs));
		bs.rx[1].sql_open.value = 0;
		CHECK(!rig_rx_busy(&bs));
	}
}

//
// Addition 29: Tone Squelch Type and DTCS Code/Polarity, read at start-up, set (IC-705)
//

static void test_tone_squelch(void)
{
	static const uint8_t C_ID_705[] = { 0xfe, 0xfe, 0xe1, 0xa4, 0x19, 0x00, 0xa4, 0xfd };
	static const uint8_t C_GET_TYPE[] = { 0xfe, 0xfe, 0xa4, 0xe1, 0x16, 0x5d, 0xfd };
	static const uint8_t C_GET_DTCS[] = { 0xfe, 0xfe, 0xa4, 0xe1, 0x1b, 0x02, 0xfd };
	static const uint8_t C_TYPE_DTCS[] = { 0xfe, 0xfe, 0xe1, 0xa4, 0x16, 0x5d, 0x03, 0xfd };
	static const uint8_t C_DTCS_IN[] = { 0xfe, 0xfe, 0xe1, 0xa4, 0x1b, 0x02, 0x10, 0x00, 0x23, 0xfd };
	static const uint8_t C_SET_DTCS[] = { 0xfe, 0xfe, 0xa4, 0xe1, 0x1b, 0x02, 0x01, 0x07, 0x54, 0xfd };
	static const uint8_t C_SET_TYPE[] = { 0xfe, 0xfe, 0xa4, 0xe1, 0x16, 0x5d, 0x02, 0xfd };
	const struct radio_state *st = &G_RIG.st;
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_705, sizeof(C_ID_705));
	CHECK(G_RIG.have_caps && st->receivers == 1);

	G.n = 0;
	for (ticks = 0; ticks < 600 && !sent(C_GET_DTCS, sizeof(C_GET_DTCS)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_TYPE, sizeof(C_GET_TYPE)));
	CHECK(sent(C_GET_DTCS, sizeof(C_GET_DTCS)));

	feed(C_TYPE_DTCS, sizeof(C_TYPE_DTCS));
	CHECK(st->tone_type.valid && st->tone_type.value == 3);
	feed(C_DTCS_IN, sizeof(C_DTCS_IN));
	CHECK(st->dtcs.valid && st->dtcs.value == 2023);	/* TX reverse, RX normal, 023 */

	G.n = 0;
	CHECK(rig_set_value(&G_RIG, "DTCS Code/Polarity", 0, 1754) == 0);
	CHECK(rig_set_value(&G_RIG, "DTCS Code/Polarity", 0, 4023) == RIG_ERR_RANGE);
	CHECK(rig_set_value(&G_RIG, "DTCS Code/Polarity", 0, 778) == RIG_ERR_RANGE);
	CHECK(rig_set_value(&G_RIG, "Tone Squelch Type", 0, 2) == 0);
	for (ticks = 0; ticks < 100 && G.n < 4; ticks++)
		tick_n(1, &t);
	CHECK(sent(C_SET_DTCS, sizeof(C_SET_DTCS)));
	CHECK(sent(C_SET_TYPE, sizeof(C_SET_TYPE)));
}

// Addition 39: the band stacking register, read with its band and register, decoded
static void test_band_stack(void)
{
	static const uint8_t C_ID_705[] = { 0xfe, 0xfe, 0xe1, 0xa4, 0x19, 0x00, 0xa4, 0xfd };
	static const uint8_t C_READ_80M[] = { 0xfe, 0xfe, 0xa4, 0xe1, 0x1a, 0x01, 0x02, 0x01, 0xfd };
	static const uint8_t C_READ_20M[] = { 0xfe, 0xfe, 0xa4, 0xe1, 0x1a, 0x01, 0x05, 0x01, 0xfd };
	static const uint8_t C_BSR_80M[] = {
		0xfe, 0xfe, 0xe1, 0xa4, 0x1a, 0x01, 0x02, 0x01,
		0x00, 0x00, 0x70, 0x03, 0x00,	/* 3.700 MHz */
		0x00, 0x02,			/* LSB, FIL2 */
		0x01,				/* data on (the IC-705's own data byte, MemFormat i) */
		0x00, 0x08, 0x85, 0x00, 0x08, 0x85,
		0xfd
	};
	static const uint8_t C_BSR_SHORT[] = {
		0xfe, 0xfe, 0xe1, 0xa4, 0x1a, 0x01, 0x05, 0x01,
		0x00, 0x00, 0x07, 0x14, 0x00,	/* 14.070 MHz */
		0x01, 0x01,			/* USB, FIL1; no data byte */
		0xfd
	};
	struct radio_band_stack *b = &G_RIG.bstack;
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_705, sizeof(C_ID_705));
	CHECK(G_RIG.have_caps);

	CHECK(rig_read_band_stack(&G_RIG, 0) == RIG_ERR_RANGE);
	CHECK(rig_read_band_stack(&G_RIG, 100) == RIG_ERR_RANGE);

	// Two band keys before the first goes out: only the later read is sent (unique)
	G.n = 0;
	CHECK(rig_read_band_stack(&G_RIG, 5) == 0);
	CHECK(rig_read_band_stack(&G_RIG, 2) == 0);
	for (ticks = 0; ticks < 600 && !sent(C_READ_80M, sizeof(C_READ_80M)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_READ_80M, sizeof(C_READ_80M)));
	CHECK(!sent(C_READ_20M, sizeof(C_READ_20M)));
	CHECK(!b->valid && G_RIG.bstack_seq == 0);

	feed(C_BSR_80M, sizeof(C_BSR_80M));
	CHECK(G_RIG.bstack_seq == 1);
	CHECK(b->valid && b->bsr == 2 && b->reg == 1);
	CHECK(b->freq_hz == 3700000);
	CHECK(b->mode_reg == 0 && b->mode_num == 0);	/* LSB */
	CHECK(b->filter == 2 && b->data == 1);

	// Without the data / tone byte: data off
	feed(C_BSR_SHORT, sizeof(C_BSR_SHORT));
	CHECK(G_RIG.bstack_seq == 2);
	CHECK(b->valid && b->bsr == 5 && b->freq_hz == 14070000);
	CHECK(b->mode_num == 1 && b->filter == 1 && b->data == 0);
}

//
// Addition 40: VSC Status (16 4C, the IC-7851 CI-V manual), per receiver on Command29:
// read at start-up for both, decoded, set
//

static void test_vsc(void)
{
	static const uint8_t C_ID_785X[] = { 0xfe, 0xfe, 0xe1, 0x8e, 0x19, 0x00, 0x8e, 0xfd };
	static const uint8_t C_GET_MAIN[] = { 0xfe, 0xfe, 0x8e, 0xe1, 0x29, 0x00, 0x16, 0x4c, 0xfd };
	static const uint8_t C_GET_SUB[] = { 0xfe, 0xfe, 0x8e, 0xe1, 0x29, 0x01, 0x16, 0x4c, 0xfd };
	static const uint8_t C_VSC_SUB_ON[] = { 0xfe, 0xfe, 0xe1, 0x8e, 0x29, 0x01, 0x16, 0x4c, 0x01, 0xfd };
	static const uint8_t C_VSC_MAIN_OFF[] = { 0xfe, 0xfe, 0xe1, 0x8e, 0x29, 0x00, 0x16, 0x4c, 0x00, 0xfd };
	static const uint8_t C_SET_MAIN_ON[] = { 0xfe, 0xfe, 0x8e, 0xe1, 0x29, 0x00, 0x16, 0x4c, 0x01, 0xfd };
	const struct radio_state *st = &G_RIG.st;
	const struct rig_cmd *c;
	char err[256];
	int64_t t = 0;
	int ticks;

	CHECK(rigfile_load(&G_DEF, "rigs/IC-785x.rig", err, sizeof(err)) == 0);
	c = rigfile_cmd(&G_DEF, "VSC Status");
	CHECK(c != NULL && c->n == 2 && c->bytes[0] == 0x16 && c->bytes[1] == 0x4c && c->get && c->set && c->cmd29);

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_785X, sizeof(C_ID_785X));
	CHECK(G_RIG.have_caps && st->receivers == 2);
	G.n = 0;
	for (ticks = 0; ticks < 600 && !(sent(C_GET_MAIN, sizeof(C_GET_MAIN)) && sent(C_GET_SUB, sizeof(C_GET_SUB))); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_MAIN, sizeof(C_GET_MAIN)));
	CHECK(sent(C_GET_SUB, sizeof(C_GET_SUB)));
	feed(C_VSC_SUB_ON, sizeof(C_VSC_SUB_ON));
	feed(C_VSC_MAIN_OFF, sizeof(C_VSC_MAIN_OFF));
	CHECK(st->rx[1].vsc.valid && st->rx[1].vsc.value == 1);
	CHECK(st->rx[0].vsc.valid && st->rx[0].vsc.value == 0);

	G.n = 0;
	CHECK(rig_set_value(&G_RIG, "VSC Status", 0, 1) == 0);
	for (ticks = 0; ticks < 100 && !sent(C_SET_MAIN_ON, sizeof(C_SET_MAIN_ON)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_SET_MAIN_ON, sizeof(C_SET_MAIN_ON)));
}

//
// Addition 41: Scope Averaging, the rig's own (1A 05 0178 on the IC-705; the number per
// rig from its CI-V manual): read at start-up, decoded, set
//

static void test_scope_avg(void)
{
	static const uint8_t C_ID_705[] = { 0xfe, 0xfe, 0xe1, 0xa4, 0x19, 0x00, 0xa4, 0xfd };
	static const uint8_t C_GET[] = { 0xfe, 0xfe, 0xa4, 0xe1, 0x1a, 0x05, 0x01, 0x78, 0xfd };
	static const uint8_t C_AVG_3[] = { 0xfe, 0xfe, 0xe1, 0xa4, 0x1a, 0x05, 0x01, 0x78, 0x02, 0xfd };
	static const uint8_t C_SET_4[] = { 0xfe, 0xfe, 0xa4, 0xe1, 0x1a, 0x05, 0x01, 0x78, 0x03, 0xfd };
	static const struct { const char *file; uint8_t hi; uint8_t lo; } C_RIGS[] = {
		{ "rigs/IC-705.rig", 0x01, 0x78 }, { "rigs/IC-9700.rig", 0x01, 0x92 },
		{ "rigs/IC-7610.rig", 0x01, 0x70 }, { "rigs/IC-785x.rig", 0x01, 0x87 },
		{ "rigs/IC-7760.rig", 0x02, 0x12 },
	};
	const struct radio_state *st = &G_RIG.st;
	const struct rig_cmd *c;
	char err[256];
	int64_t t = 0;
	int ticks;

	for (size_t i = 0; i < sizeof(C_RIGS) / sizeof(C_RIGS[0]); i++) {
		CHECK(rigfile_load(&G_DEF, C_RIGS[i].file, err, sizeof(err)) == 0);
		c = rigfile_cmd(&G_DEF, "Scope Averaging");
		CHECK(c != NULL && c->n == 4 && c->bytes[0] == 0x1a && c->bytes[1] == 0x05 &&
			c->bytes[2] == C_RIGS[i].hi && c->bytes[3] == C_RIGS[i].lo && c->get && c->set && c->max == 3);
	}

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_705, sizeof(C_ID_705));
	CHECK(G_RIG.have_caps);
	G.n = 0;
	for (ticks = 0; ticks < 600 && !sent(C_GET, sizeof(C_GET)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET, sizeof(C_GET)));
	feed(C_AVG_3, sizeof(C_AVG_3));
	CHECK(st->scope_avg.valid && st->scope_avg.value == 2);

	G.n = 0;
	CHECK(rig_set_value(&G_RIG, "Scope Averaging", 0, 3) == 0);
	CHECK(rig_set_value(&G_RIG, "Scope Averaging", 0, 4) == RIG_ERR_RANGE);
	for (ticks = 0; ticks < 100 && !sent(C_SET_4, sizeof(C_SET_4)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_SET_4, sizeof(C_SET_4)));
}

//
// Addition 42: AGC read for each receiver at start-up, and again (with the filter) for a
// receiver whose mode changed: the rig keeps AGC per mode (IC-785x, RX Mode 26 rr)
//

static void test_agc_follows_mode(void)
{
	static const uint8_t C_ID_785X[] = { 0xfe, 0xfe, 0xe1, 0x8e, 0x19, 0x00, 0x8e, 0xfd };
	static const uint8_t C_GET_AGC_MAIN[] = { 0xfe, 0xfe, 0x8e, 0xe1, 0x29, 0x00, 0x16, 0x12, 0xfd };
	static const uint8_t C_GET_AGC_SUB[] = { 0xfe, 0xfe, 0x8e, 0xe1, 0x29, 0x01, 0x16, 0x12, 0xfd };
	static const uint8_t C_MAIN_USB[] = { 0xfe, 0xfe, 0xe1, 0x8e, 0x26, 0x00, 0x01, 0x00, 0x01, 0xfd };
	static const uint8_t C_MAIN_CW[] = { 0xfe, 0xfe, 0xe1, 0x8e, 0x26, 0x00, 0x03, 0x00, 0x01, 0xfd };
	static const uint8_t C_SUB_USB[] = { 0xfe, 0xfe, 0xe1, 0x8e, 0x26, 0x01, 0x01, 0x00, 0x01, 0xfd };
	static const uint8_t C_SUB_AM[] = { 0xfe, 0xfe, 0xe1, 0x8e, 0x26, 0x01, 0x02, 0x00, 0x01, 0xfd };
	static const uint8_t C_AGC_MAIN_FAST[] = { 0xfe, 0xfe, 0xe1, 0x8e, 0x29, 0x00, 0x16, 0x12, 0x01, 0xfd };
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_785X, sizeof(C_ID_785X));
	CHECK(G_RIG.have_caps && G_RIG.st.receivers == 2);

	// Start-up: both receivers' AGC
	G.n = 0;
	for (ticks = 0; ticks < 600 && !(sent(C_GET_AGC_MAIN, sizeof(C_GET_AGC_MAIN)) &&
			sent(C_GET_AGC_SUB, sizeof(C_GET_AGC_SUB))); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_AGC_MAIN, sizeof(C_GET_AGC_MAIN)));
	CHECK(sent(C_GET_AGC_SUB, sizeof(C_GET_AGC_SUB)));

	// The modes known; let the start-up reads go out
	feed(C_MAIN_USB, sizeof(C_MAIN_USB));
	feed(C_SUB_USB, sizeof(C_SUB_USB));
	tick_n(600, &t);

	// MAIN to CW: its AGC read within a few ticks (the queue's next turn), SUB's not
	G.n = 0;
	feed(C_MAIN_CW, sizeof(C_MAIN_CW));
	for (ticks = 0; ticks < 8 && !sent(C_GET_AGC_MAIN, sizeof(C_GET_AGC_MAIN)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_AGC_MAIN, sizeof(C_GET_AGC_MAIN)));
	CHECK(!sent(C_GET_AGC_SUB, sizeof(C_GET_AGC_SUB)));
	feed(C_AGC_MAIN_FAST, sizeof(C_AGC_MAIN_FAST));
	CHECK(G_RIG.st.rx[0].agc.valid && G_RIG.st.rx[0].agc.value == 1);

	// SUB to AM: SUB's
	G.n = 0;
	feed(C_SUB_AM, sizeof(C_SUB_AM));
	for (ticks = 0; ticks < 8 && !sent(C_GET_AGC_SUB, sizeof(C_GET_AGC_SUB)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_AGC_SUB, sizeof(C_GET_AGC_SUB)));
}

//
// Addition 43: on a Command29 rig the receiver values the rig file polls for MAIN only
// are polled for SUB as well (IC-785x: P.AMP, ATT, RF Gain, ANT); Mic Gain read (IC-705)
//

static void test_sub_polled(void)
{
	static const uint8_t C_ID_785X[] = { 0xfe, 0xfe, 0xe1, 0x8e, 0x19, 0x00, 0x8e, 0xfd };
	static const uint8_t C_ID_705[] = { 0xfe, 0xfe, 0xe1, 0xa4, 0x19, 0x00, 0xa4, 0xfd };
	static const uint8_t C_PRE_SUB[] = { 0xfe, 0xfe, 0x8e, 0xe1, 0x29, 0x01, 0x16, 0x02, 0xfd };
	static const uint8_t C_ATT_SUB[] = { 0xfe, 0xfe, 0x8e, 0xe1, 0x29, 0x01, 0x11, 0xfd };
	static const uint8_t C_RFG_SUB[] = { 0xfe, 0xfe, 0x8e, 0xe1, 0x29, 0x01, 0x14, 0x02, 0xfd };
	static const uint8_t C_ANT_SUB[] = { 0xfe, 0xfe, 0x8e, 0xe1, 0x29, 0x01, 0x12, 0xfd };
	static const uint8_t C_MIC_GET[] = { 0xfe, 0xfe, 0xa4, 0xe1, 0x14, 0x0b, 0xfd };
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_785X, sizeof(C_ID_785X));
	CHECK(G_RIG.have_caps && G_RIG.st.receivers == 2);
	G.n = 0;
	for (ticks = 0; ticks < 3000 && !(sent(C_PRE_SUB, sizeof(C_PRE_SUB)) && sent(C_ATT_SUB, sizeof(C_ATT_SUB)) &&
			sent(C_RFG_SUB, sizeof(C_RFG_SUB)) && sent(C_ANT_SUB, sizeof(C_ANT_SUB))); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_PRE_SUB, sizeof(C_PRE_SUB)));
	CHECK(sent(C_ATT_SUB, sizeof(C_ATT_SUB)));
	CHECK(sent(C_RFG_SUB, sizeof(C_RFG_SUB)));
	CHECK(sent(C_ANT_SUB, sizeof(C_ANT_SUB)));

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_705, sizeof(C_ID_705));
	CHECK(G_RIG.have_caps);
	G.n = 0;
	for (ticks = 0; ticks < 600 && !sent(C_MIC_GET, sizeof(C_MIC_GET)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_MIC_GET, sizeof(C_MIC_GET)));
}

//
// Addition 44: the duplex offset (0C, IC-9700): read when duplex comes on and at TX on
// with duplex, decoded (three BCD bytes, 100 Hz first)
//

static void test_dup_offset(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_GET_OFF[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x0c, 0xfd };
	static const uint8_t C_SPLIT_ON[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x0f, 0x01, 0xfd };
	static const uint8_t C_DUP_PLUS[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x0f, 0x12, 0xfd };
	static const uint8_t C_OFF_1600K[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x0c, 0x00, 0x60, 0x01, 0xfd };
	static const uint8_t C_TX_ON[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x1c, 0x00, 0x01, 0xfd };
	const struct radio_state *st = &G_RIG.st;
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps);
	feed(C_SPLIT_ON, sizeof(C_SPLIT_ON));
	tick_n(600, &t);	/* the start-up reads out of the way */

	// Split is no duplex: no offset read for it
	G.n = 0;
	for (ticks = 0; ticks < 6; ticks++)
		tick_n(1, &t);
	CHECK(!sent(C_GET_OFF, sizeof(C_GET_OFF)));

	// DUP+: the offset read at once, decoded
	G.n = 0;
	feed(C_DUP_PLUS, sizeof(C_DUP_PLUS));
	CHECK(st->split.valid && st->split.value == 0x12);
	for (ticks = 0; ticks < 8 && !sent(C_GET_OFF, sizeof(C_GET_OFF)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_OFF, sizeof(C_GET_OFF)));
	feed(C_OFF_1600K, sizeof(C_OFF_1600K));
	CHECK(st->dup_offset.valid && st->dup_offset.value == 1600000);

	// TX on with duplex: read again
	G.n = 0;
	feed(C_TX_ON, sizeof(C_TX_ON));
	for (ticks = 0; ticks < 8 && !sent(C_GET_OFF, sizeof(C_GET_OFF)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_OFF, sizeof(C_GET_OFF)));
}

//
// Addition 45: band groups (IC-9700: one band each), dual watch off is MAIN alone (no SUB
// read), the duplex offset read again on a selection or band change, no PBT read in FM
//

static void test_band_groups(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_DW_OFF[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x16, 0x59, 0x00, 0xfd };
	static const uint8_t C_DW_ON[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x16, 0x59, 0x01, 0xfd };
	static const uint8_t C_SEL_MAIN[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x07, 0xd2, 0x00, 0xfd };
	static const uint8_t C_SEL_SUB[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x07, 0xd2, 0x01, 0xfd };
	static const uint8_t C_GET_SUB_SEL[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x07, 0xd1, 0xfd };
	static const uint8_t C_DUP_PLUS[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x0f, 0x12, 0xfd };
	static const uint8_t C_GET_OFF[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x0c, 0xfd };
	static const uint8_t C_MAIN_145[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x25, 0x00, 0x00, 0x50, 0x57, 0x45, 0x01, 0xfd };
	static const uint8_t C_MAIN_1298[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x25, 0x00, 0x00, 0x00, 0x30, 0x98, 0x12, 0xfd };
	static const uint8_t C_MAIN_FM[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x26, 0x00, 0x05, 0x00, 0x01, 0xfd };
	static const uint8_t C_MAIN_USB[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x26, 0x00, 0x01, 0x00, 0x01, 0xfd };
	static const uint8_t C_GET_PBT_IN[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x14, 0x07, 0xfd };
	static const uint8_t C_GET_SPLIT[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x0f, 0xfd };
	const struct radio_state *st = &G_RIG.st;
	char err[256];
	uint64_t lo = 0;
	uint64_t hi = 0;
	int64_t t = 0;
	int ticks;

	// The groups and the band spans from the rig file
	CHECK(rigfile_load(&G_DEF, "rigs/IC-9700.rig", err, sizeof(err)) == 0);
	CHECK(rigfile_band_group(&G_DEF, 145575000) == 1);
	CHECK(rigfile_band_group(&G_DEF, 430125000) == 2);
	CHECK(rigfile_band_group(&G_DEF, 1298378100) == 3);
	CHECK(rigfile_band_group(&G_DEF, 50000000) == 0);
	CHECK(G_DEF.att_max_hz == 0);	/* IC-9700: ATT on every band */
	CHECK(rigfile_band_span(&G_DEF, 145575000, &lo, &hi) && lo == 144000000 && hi == 148000000);
	CHECK(rigfile_band_span(&G_DEF, 435000000, &lo, &hi) && lo == 420000000 && hi == 450000000);
	CHECK(!rigfile_band_span(&G_DEF, 50000000, &lo, &hi));
	CHECK(rigfile_load(&G_DEF, "rigs/IC-7760.rig", err, sizeof(err)) == 0);
	CHECK(rigfile_band_group(&G_DEF, 14074000) == 0);
	// AttenuatorMaxHz (2026-12-08): the IC-705 has no ATT above 4 m
	CHECK(rigfile_load(&G_DEF, "rigs/IC-705.rig", err, sizeof(err)) == 0);
	CHECK(G_DEF.att_max_hz == 74799999u);
	// 4 m (2026-12-08, RX on the IC-705): the first band holding 70.2 MHz is 4m, not Gen
	{
		const char *name = "";

		for (size_t i = 0; i < G_DEF.n_bands && name[0] == '\0'; i++)
			if (70200000u >= G_DEF.bands[i].start && 70200000u <= G_DEF.bands[i].end)
				name = G_DEF.bands[i].name;
		CHECK(strcmp(name, "4m") == 0);
	}

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps);
	feed(C_SEL_MAIN, sizeof(C_SEL_MAIN));
	feed(C_MAIN_145, sizeof(C_MAIN_145));

	// Dual watch off: MAIN alone, SUB shown off and not read
	feed(C_DW_OFF, sizeof(C_DW_OFF));
	CHECK(st->sub_off);
	G.n = 0;
	tick_n(600, &t);
	CHECK(!sent(C_GET_SUB_SEL, sizeof(C_GET_SUB_SEL)));

	// On again: SUB read soon
	feed(C_DW_ON, sizeof(C_DW_ON));
	CHECK(!st->sub_off);
	G.n = 0;
	for (ticks = 0; ticks < 600 && !sent(C_GET_SUB_SEL, sizeof(C_GET_SUB_SEL)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_SUB_SEL, sizeof(C_GET_SUB_SEL)));
	tick_n(50, &t);

	// Duplex on: the offset read again when SUB is selected, and on MAIN's band change
	feed(C_DUP_PLUS, sizeof(C_DUP_PLUS));
	tick_n(50, &t);
	G.n = 0;
	feed(C_SEL_SUB, sizeof(C_SEL_SUB));
	for (ticks = 0; ticks < 8 && !sent(C_GET_OFF, sizeof(C_GET_OFF)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_OFF, sizeof(C_GET_OFF)));
	feed(C_SEL_MAIN, sizeof(C_SEL_MAIN));
	tick_n(50, &t);
	G.n = 0;
	feed(C_MAIN_1298, sizeof(C_MAIN_1298));
	for (ticks = 0; ticks < 8 && !sent(C_GET_OFF, sizeof(C_GET_OFF)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_OFF, sizeof(C_GET_OFF)));
	CHECK(sent(C_GET_SPLIT, sizeof(C_GET_SPLIT)));	/* addition 47 */

	// FM: no PBT read (the rig refuses it); USB: read
	feed(C_MAIN_FM, sizeof(C_MAIN_FM));
	G.n = 0;
	tick_n(1200, &t);
	CHECK(!sent(C_GET_PBT_IN, sizeof(C_GET_PBT_IN)));
	feed(C_MAIN_USB, sizeof(C_MAIN_USB));
	G.n = 0;
	for (ticks = 0; ticks < 1200 && !sent(C_GET_PBT_IN, sizeof(C_GET_PBT_IN)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_PBT_IN, sizeof(C_GET_PBT_IN)));
}

//
// Addition 46: the IC-9700 transmits on MAIN with MAIN's duplex; with SUB selected 0F /
// 0C answer for SUB: tx_split / tx_dup_offset keep MAIN's, 0F read again back on MAIN
//

static void test_tx_dup_main(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_SEL_MAIN[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x07, 0xd2, 0x00, 0xfd };
	static const uint8_t C_SEL_SUB[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x07, 0xd2, 0x01, 0xfd };
	static const uint8_t C_DUP_MINUS[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x0f, 0x11, 0xfd };
	static const uint8_t C_DUP_PLUS[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x0f, 0x12, 0xfd };
	static const uint8_t C_OFF_600K[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x0c, 0x00, 0x60, 0x00, 0xfd };
	static const uint8_t C_OFF_1600K[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x0c, 0x00, 0x60, 0x01, 0xfd };
	static const uint8_t C_GET_SPLIT[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x0f, 0xfd };
	const struct radio_state *st = &G_RIG.st;
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps && G_RIG.xchg_capable);
	tick_n(600, &t);

	// MAIN selected: DUP- 600 kHz, the TX band's too
	feed(C_SEL_MAIN, sizeof(C_SEL_MAIN));
	feed(C_DUP_MINUS, sizeof(C_DUP_MINUS));
	feed(C_OFF_600K, sizeof(C_OFF_600K));
	CHECK(st->tx_split.valid && st->tx_split.value == 0x11);
	CHECK(st->tx_dup_offset.valid && st->tx_dup_offset.value == 600000);

	// SUB selected: SUB's DUP+ 1.6 MHz shown as the selected band's, TX keeps MAIN's
	feed(C_SEL_SUB, sizeof(C_SEL_SUB));
	feed(C_DUP_PLUS, sizeof(C_DUP_PLUS));
	feed(C_OFF_1600K, sizeof(C_OFF_1600K));
	CHECK(st->split.value == 0x12 && st->dup_offset.value == 1600000);
	CHECK(st->tx_split.value == 0x11 && st->tx_dup_offset.value == 600000);

	// Back on MAIN: 0F read at once, MAIN's answers the TX band's again
	G.n = 0;
	feed(C_SEL_MAIN, sizeof(C_SEL_MAIN));
	for (ticks = 0; ticks < 8 && !sent(C_GET_SPLIT, sizeof(C_GET_SPLIT)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_SPLIT, sizeof(C_GET_SPLIT)));
	feed(C_DUP_MINUS, sizeof(C_DUP_MINUS));
	feed(C_OFF_600K, sizeof(C_OFF_600K));
	CHECK(st->tx_split.value == 0x11 && st->tx_dup_offset.value == 600000);
	CHECK(st->split.value == 0x11 && st->dup_offset.value == 600000);
}

//
// Addition 48: satellite mode (IC-9700) polled; seen on, switched off at once
//

static void test_sat_mode_off(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_GET_SAT[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x16, 0x5a, 0xfd };
	static const uint8_t C_SAT_ON[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x16, 0x5a, 0x01, 0xfd };
	static const uint8_t C_SAT_OFF_SET[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x16, 0x5a, 0x00, 0xfd };
	const struct radio_state *st = &G_RIG.st;
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps);

	// Polled
	G.n = 0;
	for (ticks = 0; ticks < 3000 && !sent(C_GET_SAT, sizeof(C_GET_SAT)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_SAT, sizeof(C_GET_SAT)));

	// On: switched off
	G.n = 0;
	feed(C_SAT_ON, sizeof(C_SAT_ON));
	CHECK(st->sat_mode.valid && st->sat_mode.value == 1);
	for (ticks = 0; ticks < 8 && !sent(C_SAT_OFF_SET, sizeof(C_SAT_OFF_SET)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_SAT_OFF_SET, sizeof(C_SAT_OFF_SET)));
}

//
// Addition 50: IC-9700 receiver settings (no receiver byte) kept for the selected
// receiver; a set for the other one selects it first
//

static void test_rx_settings_by_selection(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_SEL_MAIN_ST[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x07, 0xd2, 0x00, 0xfd };
	static const uint8_t C_SEL_SUB_ST[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x07, 0xd2, 0x01, 0xfd };
	static const uint8_t C_ATT_10[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x11, 0x10, 0xfd };
	static const uint8_t C_ATT_OFF[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x11, 0x00, 0xfd };
	static const uint8_t C_SEL_MAIN[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x07, 0xd2, 0x00, 0xfd };
	static const uint8_t C_SET_ATT_10[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x11, 0x10, 0xfd };
	const struct radio_state *st = &G_RIG.st;
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps && G_RIG.xchg_capable);

	// MAIN selected: MAIN's ATT; SUB selected: SUB's, MAIN's kept
	feed(C_SEL_MAIN_ST, sizeof(C_SEL_MAIN_ST));
	feed(C_ATT_10, sizeof(C_ATT_10));
	CHECK(st->rx[0].attenuator.valid && st->rx[0].attenuator.value == 10);
	CHECK(!st->rx[1].attenuator.valid);
	feed(C_SEL_SUB_ST, sizeof(C_SEL_SUB_ST));
	feed(C_ATT_OFF, sizeof(C_ATT_OFF));
	CHECK(st->rx[1].attenuator.valid && st->rx[1].attenuator.value == 0);
	CHECK(st->rx[0].attenuator.value == 10);
	{
		// The one S meter is the selected band's: SUB's goes to the rig's meter too
		static const uint8_t C_S_50[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x15, 0x02, 0x00, 0x50, 0xfd };

		feed(C_S_50, sizeof(C_S_50));
		CHECK(st->meter[RADIO_METER_S].valid && st->meter[RADIO_METER_S].raw == 50);
		CHECK(st->rx[1].s_meter.valid && st->rx[1].s_meter.raw == 50);
	}

	// SUB selected, a set for MAIN: MAIN selected first, then the set
	tick_n(600, &t);
	G.n = 0;
	CHECK(rig_set_value(&G_RIG, "Attenuator Status", 0, 10) == 0);
	CHECK(st->rx_selected.value == 0);
	for (ticks = 0; ticks < 20 && !sent(C_SET_ATT_10, sizeof(C_SET_ATT_10)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_SEL_MAIN, sizeof(C_SEL_MAIN)) && sent(C_SET_ATT_10, sizeof(C_SET_ATT_10)));
	CHECK(sent_at(C_SEL_MAIN, sizeof(C_SEL_MAIN)) < sent_at(C_SET_ATT_10, sizeof(C_SET_ATT_10)));
}

//
// Addition 52: SWR at 3:1 or more while transmitting counted in a row; a lower reading
// or RX starts again
//

static void test_swr_high(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_TX_ON[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x1c, 0x00, 0x01, 0xfd };
	static const uint8_t C_TX_OFF[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x1c, 0x00, 0x00, 0xfd };
	static const uint8_t C_SWR_3[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x15, 0x12, 0x01, 0x20, 0xfd };
	static const uint8_t C_SWR_15[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x15, 0x12, 0x00, 0x48, 0xfd };
	int64_t t = 0;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps);

	// RX: not counted
	feed(C_SWR_3, sizeof(C_SWR_3));
	CHECK(G_RIG.swr_high == 0);

	// TX: two high, one low (starts again), three high
	feed(C_TX_ON, sizeof(C_TX_ON));
	feed(C_SWR_3, sizeof(C_SWR_3));
	feed(C_SWR_3, sizeof(C_SWR_3));
	CHECK(G_RIG.swr_high == 2);
	feed(C_SWR_15, sizeof(C_SWR_15));
	CHECK(G_RIG.swr_high == 0);
	feed(C_SWR_3, sizeof(C_SWR_3));
	feed(C_SWR_3, sizeof(C_SWR_3));
	feed(C_SWR_3, sizeof(C_SWR_3));
	CHECK(G_RIG.swr_high == 3);
	feed(C_TX_OFF, sizeof(C_TX_OFF));
	feed(C_SWR_3, sizeof(C_SWR_3));
	CHECK(G_RIG.swr_high == 0);
}

//
// Addition 54: IC-9700 memories by band group: 1A 00 <group> <channel>, the group MAIN's
// band's; FF after the channel an empty one; another group's answer not taken
//

static void test_memory_groups(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_MAIN_145[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x25, 0x00, 0x00, 0x00, 0x50, 0x45, 0x01, 0xfd };
	static const uint8_t C_MAIN_435[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x25, 0x00, 0x00, 0x00, 0x00, 0x35, 0x04, 0xfd };
	static const uint8_t C_READ_1_5[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x1a, 0x00, 0x01, 0x00, 0x05, 0xfd };
	static const uint8_t C_READ_2_5[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x1a, 0x00, 0x02, 0x00, 0x05, 0xfd };
	static const uint8_t C_MEM_1_5[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x1a, 0x00, 0x01, 0x00, 0x05, 0x00,
		0x00, 0x00, 0x75, 0x45, 0x01, 0x05, 0x01, 0xfd };
	static const uint8_t C_MEM_1_6_EMPTY[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x1a, 0x00, 0x01, 0x00, 0x06, 0xff, 0xfd };
	struct radio_memory m;
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps);
	feed(C_MAIN_145, sizeof(C_MAIN_145));

	// MAIN on 2 m: group 01
	G.n = 0;
	CHECK(rig_read_memory(&G_RIG, 5) == 0);
	for (ticks = 0; ticks < 3000 && !sent(C_READ_1_5, sizeof(C_READ_1_5)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_READ_1_5, sizeof(C_READ_1_5)));
	feed(C_MEM_1_5, sizeof(C_MEM_1_5));
	CHECK(rig_get_memory(&G_RIG, 5, &m) && !m.empty && m.freq_hz == 145750000u && m.mode_reg == 5);
	feed(C_MEM_1_6_EMPTY, sizeof(C_MEM_1_6_EMPTY));
	CHECK(rig_get_memory(&G_RIG, 6, &m) && m.empty);

	// MAIN on 70 cm: group 02, the 2 m table gone; a group 01 answer not taken
	feed(C_MAIN_435, sizeof(C_MAIN_435));
	G.n = 0;
	CHECK(rig_read_memory(&G_RIG, 5) == 0);
	for (ticks = 0; ticks < 3000 && !sent(C_READ_2_5, sizeof(C_READ_2_5)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_READ_2_5, sizeof(C_READ_2_5)));
	CHECK(!rig_get_memory(&G_RIG, 5, &m));
	feed(C_MEM_1_5, sizeof(C_MEM_1_5));
	CHECK(!rig_get_memory(&G_RIG, 5, &m));
}

//
// Addition 55: the duplex offset set (0D), three BCD bytes in 100 Hz, read back with 0C
//

static void test_offset_set(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_SET_7600K[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x0d, 0x00, 0x60, 0x07, 0xfd };
	static const uint8_t C_GET_OFF[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x0c, 0xfd };
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps);
	tick_n(600, &t);

	G.n = 0;
	CHECK(rig_set_value(&G_RIG, "Send Freq Offset", 0, 7600000) == 0);
	for (ticks = 0; ticks < 3000 && !sent(C_GET_OFF, sizeof(C_GET_OFF)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_SET_7600K, sizeof(C_SET_7600K)));
	CHECK(sent(C_GET_OFF, sizeof(C_GET_OFF)));
	CHECK(sent_at(C_SET_7600K, sizeof(C_SET_7600K)) < sent_at(C_GET_OFF, sizeof(C_GET_OFF)));
	CHECK(rig_set_value(&G_RIG, "Send Freq Offset", 0, -1) == RIG_ERR_RANGE);
}

//
// Addition 56: the filter width read again when the first mode is known and when the
// filter changes (the width's Hz depend on the mode: AM in 200 Hz steps)
//

static void test_width_follows_mode(void)
{
	static const uint8_t C_ID_705[] = { 0xfe, 0xfe, 0xe1, 0xa4, 0x19, 0x00, 0xa4, 0xfd };
	static const uint8_t C_AM_FIL2[] = { 0xfe, 0xfe, 0xe1, 0xa4, 0x04, 0x02, 0x02, 0xfd };
	static const uint8_t C_AM_FIL1[] = { 0xfe, 0xfe, 0xe1, 0xa4, 0x04, 0x02, 0x01, 0xfd };
	static const uint8_t C_GET_FW[] = { 0xfe, 0xfe, 0xa4, 0xe1, 0x1a, 0x03, 0xfd };
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_705, sizeof(C_ID_705));
	CHECK(G_RIG.have_caps);
	tick_n(600, &t);	/* the start-up reads out of the way */

	// The first mode answer: the width asked at once
	G.n = 0;
	feed(C_AM_FIL2, sizeof(C_AM_FIL2));
	for (ticks = 0; ticks < 8 && !sent(C_GET_FW, sizeof(C_GET_FW)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_FW, sizeof(C_GET_FW)));

	// The same mode and filter: not again; another filter: again
	G.n = 0;
	feed(C_AM_FIL2, sizeof(C_AM_FIL2));
	tick_n(4, &t);
	CHECK(!sent(C_GET_FW, sizeof(C_GET_FW)));
	feed(C_AM_FIL1, sizeof(C_AM_FIL1));
	for (ticks = 0; ticks < 8 && !sent(C_GET_FW, sizeof(C_GET_FW)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_FW, sizeof(C_GET_FW)));
}

//
// Addition 57: band stacking registers 1-3 read one by one (all three go out), each
// answer kept apart; register 2 / 3 never taken for the band key's register 1
//

static void test_band_stack_regs(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_GET_R1[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x1a, 0x01, 0x01, 0x01, 0xfd };
	static const uint8_t C_GET_R2[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x1a, 0x01, 0x01, 0x02, 0xfd };
	static const uint8_t C_GET_R3[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x1a, 0x01, 0x01, 0x03, 0xfd };
	static const uint8_t C_R2[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x1a, 0x01, 0x01, 0x02,
		0x00, 0x30, 0x90, 0x45, 0x01, 0x05, 0x01, 0x00, 0xfd };	/* 145.903 FM */
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps);
	tick_n(600, &t);

	G.n = 0;
	for (int reg = 1; reg <= 3; reg++)
		CHECK(rig_read_band_stack_reg(&G_RIG, 1, reg) == 0);
	CHECK(rig_read_band_stack_reg(&G_RIG, 1, 4) == RIG_ERR_RANGE);
	for (ticks = 0; ticks < 3000 && !sent(C_GET_R3, sizeof(C_GET_R3)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_R1, sizeof(C_GET_R1)) && sent(C_GET_R2, sizeof(C_GET_R2)) && sent(C_GET_R3, sizeof(C_GET_R3)));

	feed(C_R2, sizeof(C_R2));
	CHECK(G_RIG.bstack_reg[1].valid && G_RIG.bstack_reg[1].bsr == 1 && G_RIG.bstack_reg[1].reg == 2);
	CHECK(G_RIG.bstack_reg[1].freq_hz == 145903000u && G_RIG.bstack_reg[1].mode_reg == 5);
	CHECK(!G_RIG.bstack.valid);
}


//
// Addition 58: the service block (1A D0-E7) is never sent. An IC-9700 rig file whose
// Key Speed entry (14 0C) is turned into 1A D0 (All Reset): its set goes nowhere,
// the commands around it still go out
//

static bool any_service_block(void)
{
	for (size_t i = 0; i < G.n && i < C_MAX_OUT; i++) {
		if (G.len[i] > 7 && G.f[i][4] == 0x1a && G.f[i][5] >= 0xd0 && G.f[i][5] <= 0xe7)
			return true;
	}
	return false;
}

static void test_service_block(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_AF_SET[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x14, 0x01, 0x01, 0x28, 0xfd };
	char dir[] = "/tmp/test_rig_svcXXXXXX";
	char path[64];
	char line[512];
	FILE *in;
	FILE *out;
	int64_t t = 0;
	int ticks;

	if (mkdtemp(dir) == NULL) {
		G_FAILS++;
		return;
	}
	snprintf(path, sizeof(path), "%s/IC-9700.rig", dir);
	in = fopen("rigs/IC-9700.rig", "r");
	out = fopen(path, "w");
	CHECK(in != NULL && out != NULL);
	if (in == NULL || out == NULL) {
		if (in != NULL)
			fclose(in);
		if (out != NULL)
			fclose(out);
		rmdir(dir);
		return;
	}
	while (fgets(line, sizeof(line), in) != NULL) {
		char *at = strstr(line, "String=\\\\x14\\\\x0c");

		if (at != NULL)
			memcpy(at + strlen("String=\\\\x"), "1a\\\\xd0", 7);
		fputs(line, out);
	}
	fclose(in);
	fclose(out);

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, dir, 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps);
	CHECK(rigfile_cmd(&G_RIG.def, "Key Speed") != NULL &&
		rigfile_cmd(&G_RIG.def, "Key Speed")->bytes[0] == 0x1a && rigfile_cmd(&G_RIG.def, "Key Speed")->bytes[1] == 0xd0);
	G.n = 0;
	CHECK(rig_set_value(&G_RIG, "Key Speed", 0, 20) == 0);
	CHECK(rig_set_value(&G_RIG, "AF Gain", 0, 128) == 0);
	for (ticks = 0; ticks < 100 && !sent(C_AF_SET, sizeof(C_AF_SET)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_AF_SET, sizeof(C_AF_SET)));
	CHECK(!any_service_block());

	remove(path);
	rmdir(dir);
}

//
// Addition 59: an IC-9700 in a DV gateway mode refuses what it always answers. Access
// point mode (every command FA): refusing 2 and the recurring Scope On/Off stops; a read
// answered again clears it and Scope On/Off comes back; terminal mode (the watched reads
// FA, others answered): refusing 1
//

static bool watched_frame(const uint8_t *f, size_t n)
{
	return n == 7 && ((f[4] == 0x14 && (f[5] == 0x0a || f[5] == 0x0d || f[5] == 0x12)) ||
		(f[4] == 0x16 && f[5] == 0x22) || (f[4] == 0x27 && f[5] >= 0x10 && f[5] <= 0x1f));
}

static bool scope_on_frame(const uint8_t *f, size_t n)
{
	return n == 8 && f[4] == 0x27 && f[5] == 0x10 && f[6] == 0x01;
}

// Ticks for ms; every frame sent answered FA (all) or only the watched reads (and an S meter
// reading each tick); how many Scope On/Off sets went out
static int refuse_run_ms(int ms, bool all, int64_t *t)
{
	static const uint8_t C_FA[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0xfa, 0xfd };
	static const uint8_t C_SMETER[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x15, 0x02, 0x00, 0x50, 0xfd };
	int scope_on = 0;

	for (int64_t end = *t + ms; *t < end;) {
		G.n = 0;
		tick_n(1, t);
		for (size_t i = 0; i < G.n && i < C_MAX_OUT; i++) {
			if (scope_on_frame(G.f[i], G.len[i]))
				scope_on++;
			if (all || watched_frame(G.f[i], G.len[i]))
				rig_input(&G_RIG, C_FA, sizeof(C_FA), *t);
		}
		if (!all)
			rig_input(&G_RIG, C_SMETER, sizeof(C_SMETER), *t);
	}
	return scope_on;
}

// The recurring Scope On/Off is in the queue
static bool scope_on_queued(void)
{
	const int cmd = rig_cmd_index(&G_RIG, "Scope On/Off");
	const struct rig_queue_slot *q = &G_RIG.q[RIG_PRIO_HIGH];

	for (size_t i = 0; i < q->n; i++) {
		if (q->items[i].cmd == cmd && q->items[i].recurring)
			return true;
	}
	return false;
}

static void test_refusing(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_RF_POWER[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x14, 0x0a, 0x01, 0x28, 0xfd };
	const struct radio_state *st = &G_RIG.st;
	int64_t t = 0;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);

	// Access point mode from the start: the ID query refused, no rig file, refusing 2; the
	// ID answered later clears it
	for (int i = 0; i < 3; i++)
		rig_input(&G_RIG, (const uint8_t[]){ 0xfe, 0xfe, 0xe1, 0xa2, 0xfa, 0xfd }, 6, t);
	CHECK(!G_RIG.have_caps && st->refusing.valid && st->refusing.value == 2);
	rig_input(&G_RIG, C_ID_9700, sizeof(C_ID_9700), t);
	CHECK(G_RIG.have_caps && (!st->refusing.valid || st->refusing.value == 0));

	// Access point mode: every command refused
	CHECK(scope_on_queued());
	(void)refuse_run_ms(5000, true, &t);
	CHECK(st->refusing.valid && st->refusing.value == 2);
	CHECK(!scope_on_queued());	/* not sent again and again */

	// The rig answers again: cleared, Scope On/Off back (still no scope row)
	rig_input(&G_RIG, C_RF_POWER, sizeof(C_RF_POWER), t);
	CHECK(st->refusing.valid && st->refusing.value == 0);
	CHECK(scope_on_queued());

	// Terminal mode: the watched reads refused, the S meter answered
	(void)refuse_run_ms(8000, false, &t);
	CHECK(st->refusing.valid && st->refusing.value == 1);
	rig_input(&G_RIG, C_RF_POWER, sizeof(C_RF_POWER), t);
	CHECK(st->refusing.value == 0);

	// Keyed (2026-12-10): reads refused in TX do not count, nor for 2 s after; later
	// they do again
	rig_input(&G_RIG, (const uint8_t[]){ 0xfe, 0xfe, 0xe1, 0xa2, 0x1c, 0x00, 0x01, 0xfd }, 8, t);
	CHECK(st->transmit.valid && st->transmit.value == 1);
	(void)refuse_run_ms(8000, false, &t);
	CHECK(st->refusing.value == 0);
	rig_input(&G_RIG, (const uint8_t[]){ 0xfe, 0xfe, 0xe1, 0xa2, 0x1c, 0x00, 0x00, 0xfd }, 8, t);
	(void)refuse_run_ms(1000, false, &t);
	CHECK(st->refusing.value == 0);
	(void)refuse_run_ms(8000, false, &t);
	CHECK(st->refusing.value == 1);
}

//
// Addition 94: the scope's data only while it is wanted (IC-7110). Not wanted at the start:
// its output set off, its own scope not touched and nothing recurring; wanted: on, as at a
// connect; not wanted again: off, once, and a refusal that ends does not bring it back
//

static void test_scope_data(void)
{
	static const uint8_t C_ID[] = { 0xfe, 0xfe, 0xe1, 0xba, 0x19, 0x00, 0xba, 0xfd };
	static const uint8_t C_OUT_ON[] = { 0xfe, 0xfe, 0xba, 0xe1, 0x27, 0x11, 0x01, 0xfd };
	static const uint8_t C_OUT_OFF[] = { 0xfe, 0xfe, 0xba, 0xe1, 0x27, 0x11, 0x00, 0xfd };
	static const uint8_t C_ON[] = { 0xfe, 0xfe, 0xba, 0xe1, 0x27, 0x10, 0x01, 0xfd };
	int64_t t = 0;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	rig_set_scope_data(&G_RIG, false);	/* before the rig file is in */
	tick_n(3, &t);
	CHECK(count_sent(C_OUT_OFF, sizeof(C_OUT_OFF)) == 0);
	feed(C_ID, sizeof(C_ID));
	CHECK(G_RIG.have_caps);
	tick_n(12, &t);
	CHECK(count_sent(C_OUT_OFF, sizeof(C_OUT_OFF)) == 1);
	CHECK(count_sent(C_OUT_ON, sizeof(C_OUT_ON)) == 0);
	CHECK(count_sent(C_ON, sizeof(C_ON)) == 0);
	CHECK(!scope_on_queued());

	G.n = 0;
	rig_set_scope_data(&G_RIG, true);
	CHECK(scope_on_queued());
	tick_n(12, &t);
	CHECK(count_sent(C_ON, sizeof(C_ON)) >= 1);
	CHECK(count_sent(C_OUT_ON, sizeof(C_OUT_ON)) == 1);
	CHECK(count_sent(C_OUT_OFF, sizeof(C_OUT_OFF)) == 0);

	G.n = 0;
	rig_set_scope_data(&G_RIG, false);
	rig_set_scope_data(&G_RIG, false);
	CHECK(!scope_on_queued());
	tick_n(12, &t);
	CHECK(count_sent(C_OUT_OFF, sizeof(C_OUT_OFF)) == 1);
	CHECK(count_sent(C_ON, sizeof(C_ON)) == 0);
}

//
// Addition 60: GROUP down / up on an IC-705 (Memory Group, 08 A0, groups 00-99): the rig
// set to the group, round at the ends, and the channels read from it; the IC-9700 (no
// Memory Group, a group per band) browses (addition 62)
//

static void test_memory_group(void)
{
	static const uint8_t C_ID_705[] = { 0xfe, 0xfe, 0xe1, 0xa4, 0x19, 0x00, 0xa4, 0xfd };
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_GROUP_01[] = { 0xfe, 0xfe, 0xa4, 0xe1, 0x08, 0xa0, 0x00, 0x01, 0xfd };
	static const uint8_t C_GROUP_99[] = { 0xfe, 0xfe, 0xa4, 0xe1, 0x08, 0xa0, 0x00, 0x99, 0xfd };
	static const uint8_t C_READ_99_5[] = { 0xfe, 0xfe, 0xa4, 0xe1, 0x1a, 0x00, 0x00, 0x99, 0x00, 0x05, 0xfd };
	const struct radio_state *st = &G_RIG.st;
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_705, sizeof(C_ID_705));
	CHECK(G_RIG.have_caps);

	G.n = 0;
	CHECK(rig_memory_group_step(&G_RIG, 1) == 0);
	CHECK(st->mem_group.valid && st->mem_group.value == 1);
	for (ticks = 0; ticks < 50 && !sent(C_GROUP_01, sizeof(C_GROUP_01)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GROUP_01, sizeof(C_GROUP_01)));

	G.n = 0;
	CHECK(rig_memory_group_step(&G_RIG, -1) == 0);
	CHECK(rig_memory_group_step(&G_RIG, -1) == 0);	/* 00 down: round to 99 */
	CHECK(st->mem_group.value == 99);
	CHECK(rig_read_memory(&G_RIG, 5) == 0);
	for (ticks = 0; ticks < 400 && !sent(C_READ_99_5, sizeof(C_READ_99_5)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GROUP_99, sizeof(C_GROUP_99)));
	CHECK(sent(C_READ_99_5, sizeof(C_READ_99_5)));

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps);

	// Addition 62: the IC-9700 (a group per band, no Memory Group): GROUP browses the
	// other bands' memories, nothing sent; a channel picked from 70 cm while MAIN is on
	// 2 m takes MAIN there first (its frequency), then selects it
	{
		static const uint8_t C_MAIN_2M[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x25, 0x00, 0x00, 0x00, 0x50, 0x45, 0x01, 0xfd };
		static const uint8_t C_READ_70_5[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x1a, 0x00, 0x02, 0x00, 0x05, 0xfd };
		static const uint8_t C_SELECT_5[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x08, 0x00, 0x05, 0xfd };
		uint8_t mem[8 + 67 + 1];
		size_t k = 0;
		bool tuned = false;

		rig_input(&G_RIG, C_MAIN_2M, sizeof(C_MAIN_2M), t);
		G.n = 0;
		CHECK(rig_memory_group_step(&G_RIG, 1) == 0);
		CHECK(st->mem_group.valid && st->mem_group.value == 2);
		CHECK(rig_read_memory(&G_RIG, 5) == 0);
		for (ticks = 0; ticks < 400 && !sent(C_READ_70_5, sizeof(C_READ_70_5)); ticks++)
			tick_n(1, &t);
		CHECK(sent(C_READ_70_5, sizeof(C_READ_70_5)));

		// 02 / 0005: 435.000 MHz FM, "TEST"
		{
			static const uint8_t C_HEAD[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x1a, 0x00, 0x02, 0x00, 0x05, 0x00,
				0x00, 0x00, 0x00, 0x35, 0x04, 0x05, 0x01 };

			memcpy(mem, C_HEAD, sizeof(C_HEAD));
			k = sizeof(C_HEAD);
			while (k < sizeof(mem) - 1)
				mem[k++] = 0x00;
			memcpy(mem + 4 + 2 + 51, "TEST", 4);
			mem[k++] = 0xfd;
		}
		rig_input(&G_RIG, mem, k, t);
		G.n = 0;
		CHECK(rig_select_memory(&G_RIG, 5) == 0);
		for (ticks = 0; ticks < 200 && !sent(C_SELECT_5, sizeof(C_SELECT_5)); ticks++)
			tick_n(1, &t);
		CHECK(sent(C_SELECT_5, sizeof(C_SELECT_5)));
		for (size_t i = 0; i < G.n && i < C_MAX_OUT; i++)
			if (G.len[i] >= 10 && memcmp(G.f[i] + G.len[i] - 6, (const uint8_t[]){ 0x00, 0x00, 0x00, 0x35, 0x04, 0xfd }, 6) == 0)
				tuned = true;
		CHECK(tuned);

		// Back down to MAIN's band (2 m): browsing ends, then round to 23 cm
		CHECK(rig_memory_group_step(&G_RIG, -1) == 0 && st->mem_group.value == 1);
		CHECK(rig_memory_group_step(&G_RIG, -1) == 0 && st->mem_group.value == 3);
	}
}

//
// Addition 61: an IC-9700 band stacking register decoded by its MemFormat (data, duplex /
// tone mode, tone, TSQL, offset) and applied: tone squelch type, tone and TSQL, duplex and
// its offset set
//

static void test_band_stack_tone(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_TYPE[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x16, 0x5d, 0x01, 0xfd };
	static const uint8_t C_TONE[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x1b, 0x00, 0x00, 0x07, 0x70, 0xfd };
	static const uint8_t C_TSQL[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x1b, 0x01, 0x00, 0x08, 0x85, 0xfd };
	static const uint8_t C_DUP[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x0f, 0x12, 0xfd };
	static const uint8_t C_OFFSET[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x0d, 0x00, 0x60, 0x00, 0xfd };
	uint8_t frame[8 + 49 + 1];
	const struct radio_band_stack *b = &G_RIG.bstack_reg[0];
	int64_t t = 0;
	int ticks;
	size_t n = 0;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps);

	// 1A 01 01 01: 2 m register 1, 145.600 MHz FM FIL1, data off, DUP+ and TONE, tone
	// 77.0 Hz, TSQL 88.5 Hz, DTCS 023, offset 600 kHz, blank call signs
	{
		static const uint8_t C_HEAD[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x1a, 0x01, 0x01, 0x01,
			0x00, 0x00, 0x60, 0x45, 0x01, 0x05, 0x01, 0x00, 0x21, 0x00,
			0x00, 0x07, 0x70, 0x00, 0x08, 0x85, 0x00, 0x00, 0x23, 0x00, 0x00, 0x60, 0x00 };

		memcpy(frame, C_HEAD, sizeof(C_HEAD));
		n = sizeof(C_HEAD);
		while (n < sizeof(frame) - 1)
			frame[n++] = ' ';
		frame[n++] = 0xfd;
	}
	feed(frame, n);
	CHECK(b->valid && b->freq_hz == 145600000 && b->data == 0);
	CHECK(b->tone_valid && b->tone_mode == 1 && b->tone_tenths == 770 && b->tsql_tenths == 885);
	CHECK(b->dup_valid && b->duplex == 2 && b->offset_hz == 600000);

	G.n = 0;
	CHECK(rig_band_stack_apply(&G_RIG, 0, b) == 0);
	for (ticks = 0; ticks < 300 && !sent(C_OFFSET, sizeof(C_OFFSET)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_TYPE, sizeof(C_TYPE)));
	CHECK(sent(C_TONE, sizeof(C_TONE)));
	CHECK(sent(C_TSQL, sizeof(C_TSQL)));
	CHECK(sent(C_DUP, sizeof(C_DUP)));
	CHECK(sent(C_OFFSET, sizeof(C_OFFSET)));
}

//
// Addition 63: the IC-9700's D-STAR call signs read at start-up (1F 00, 1F 01, 1F 02) and
// decoded as text
//

static void test_dv_text(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_GET_MY[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x1f, 0x00, 0xfd };
	static const uint8_t C_GET_TX[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x1f, 0x01, 0xfd };
	static const uint8_t C_GET_MSG[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x1f, 0x02, 0xfd };
	static const uint8_t C_MY[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x1f, 0x00,
		'P', 'A', '0', 'X', 'Y', 'Z', ' ', ' ', '9', '7', '0', '0', 0xfd };
	static const uint8_t C_TX[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x1f, 0x01,
		'C', 'Q', 'C', 'Q', 'C', 'Q', ' ', ' ', 'P', 'I', '1', 'X', 'Y', 'Z', ' ', 'B',
		'P', 'I', '1', 'X', 'Y', 'Z', ' ', 'G', 0xfd };
	const struct radio_state *st = &G_RIG.st;
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps);
	for (ticks = 0; ticks < 800 && !(sent(C_GET_MY, sizeof(C_GET_MY)) && sent(C_GET_TX, sizeof(C_GET_TX)) &&
			sent(C_GET_MSG, sizeof(C_GET_MSG))); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_GET_MY, sizeof(C_GET_MY)) && sent(C_GET_TX, sizeof(C_GET_TX)) && sent(C_GET_MSG, sizeof(C_GET_MSG)));

	feed(C_MY, sizeof(C_MY));
	feed(C_TX, sizeof(C_TX));
	CHECK(st->dv.my_valid && strcmp(st->dv.my, "PA0XYZ  ") == 0 && strcmp(st->dv.my_note, "9700") == 0);
	CHECK(st->dv.tx_valid && strcmp(st->dv.ur, "CQCQCQ  ") == 0 && strcmp(st->dv.r1, "PI1XYZ B") == 0 &&
		strcmp(st->dv.r2, "PI1XYZ G") == 0);

	// Addition 64: UR / R1 / R2 set as one 1F 01 frame (24 characters), read back after
	{
		static const uint8_t C_SET[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x1f, 0x01,
			'R', 'E', 'F', '0', '3', '0', 'C', 'L', 'P', 'I', '1', 'U', 'T', 'R', ' ', 'B',
			'P', 'I', '1', 'U', 'T', 'R', ' ', 'G', 0xfd };

		G.n = 0;
		CHECK(rig_set_dv_tx(&G_RIG, "REF030CL", "PI1UTR B", "PI1UTR G") == 0);
		for (ticks = 0; ticks < 100 && !sent(C_GET_TX, sizeof(C_GET_TX)); ticks++)
			tick_n(1, &t);
		CHECK(sent(C_SET, sizeof(C_SET)));
		CHECK(sent(C_GET_TX, sizeof(C_GET_TX)));
		CHECK(rig_set_dv_tx(&G_RIG, "\xfa", "PI1UTR B", "PI1UTR G") == RIG_ERR_RANGE);
	}
}

//
// Addition 67: out of DV to another mode the rig's VFO mode first (07), as its CALL/DR key
// (an IC-9700 in DR stayed in DR with FM on the repeater); not between other modes
//

static int frame_at(const uint8_t *f, size_t len)
{
	for (size_t i = 0; i < G.n && i < C_MAX_OUT; i++)
		if (G.len[i] == len && memcmp(G.f[i], f, len) == 0)
			return (int)i;
	return -1;
}

static void test_dv_leaves_dr(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_DV_NOW[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x26, 0x00, 0x17, 0x00, 0x01, 0xfd };
	static const uint8_t C_FM_NOW[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x26, 0x00, 0x05, 0x00, 0x01, 0xfd };
	static const uint8_t C_VFO_MODE[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x07, 0xfd };
	int64_t t = 0;
	int ticks;
	int vfo_at;
	int mode_at = -1;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps);
	feed(C_DV_NOW, sizeof(C_DV_NOW));
	CHECK(G_RIG.st.rx[0].mode[0].valid && strcmp(G_RIG.st.rx[0].mode[0].name, "DV") == 0);

	G.n = 0;
	CHECK(rig_set_mode(&G_RIG, 0, 5, 0, 1) == 0);	/* FM */
	for (ticks = 0; ticks < 100 && mode_at < 0; ticks++) {
		tick_n(1, &t);
		for (size_t i = 0; i < G.n && i < C_MAX_OUT; i++)
			if (G.len[i] >= 8 && G.f[i][4] == 0x26 && G.f[i][5] == 0x00 && G.f[i][6] == 0x05)
				mode_at = (int)i;
	}
	vfo_at = frame_at(C_VFO_MODE, sizeof(C_VFO_MODE));
	CHECK(vfo_at >= 0 && mode_at > vfo_at);

	// FM to USB: no VFO mode
	feed(C_FM_NOW, sizeof(C_FM_NOW));
	G.n = 0;
	CHECK(rig_set_mode(&G_RIG, 0, 1, 0, 1) == 0);
	for (ticks = 0; ticks < 100; ticks++)
		tick_n(1, &t);
	CHECK(frame_at(C_VFO_MODE, sizeof(C_VFO_MODE)) < 0);
}

//
// Addition 69: in DV the receive side is read (20 02 02, 20 00 02, 20 01 02); never out
// of DV; the call signs decoded as the IC-9700 answers (02, two flag bytes); an FA to one of them
// is no refusal
//

static void test_dv_rx(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_DV_NOW[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x26, 0x00, 0x17, 0x00, 0x01, 0xfd };
	static const uint8_t C_FM_NOW[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x26, 0x00, 0x05, 0x00, 0x01, 0xfd };
	static const uint8_t C_READ_STATUS[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x20, 0x02, 0x02, 0xfd };
	static const uint8_t C_READ_CALL[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x20, 0x00, 0x02, 0xfd };
	static const uint8_t C_READ_MSG[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x20, 0x01, 0x02, 0xfd };
	// The IC-9700's answer to an echo test (trace 2026-12-11): 02, flags 00 00, caller,
	// note, UR, RPT1, RPT2
	static const uint8_t C_CALL[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x20, 0x00, 0x02, 0x00, 0x00,
		'P', 'I', '1', 'U', 'T', 'R', ' ', ' ', 'E', 'C', 'H', 'O',
		'C', 'Q', 'C', 'Q', 'C', 'Q', ' ', ' ', 'P', 'I', '1', 'U', 'T', 'R', ' ', 'G',
		'P', 'I', '1', 'U', 'T', 'R', ' ', 'B', 0xfd };
	static const uint8_t C_MSG[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x20, 0x01, 0x02,
		'H', 'e', 'l', 'l', 'o', ' ', 'f', 'r', 'o', 'm', ' ', 'A', 'm', 's', 't', 'e', 'r', 'd', 'a', 'm', 0xfd };
	static const uint8_t C_STATUS[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x20, 0x02, 0x02, 0x50, 0xfd };
	static const uint8_t C_NG[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0xfa, 0xfd };
	int64_t t = 0;
	int ticks;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps);
	feed(C_FM_NOW, sizeof(C_FM_NOW));

	// FM: none of them
	G.n = 0;
	for (ticks = 0; ticks < 400; ticks++)
		tick_n(1, &t);
	CHECK(frame_at(C_READ_STATUS, sizeof(C_READ_STATUS)) < 0 && frame_at(C_READ_CALL, sizeof(C_READ_CALL)) < 0);

	// DV: all three, within a couple of seconds
	feed(C_DV_NOW, sizeof(C_DV_NOW));
	G.n = 0;
	for (ticks = 0; ticks < 400; ticks++)
		tick_n(1, &t);
	CHECK(frame_at(C_READ_STATUS, sizeof(C_READ_STATUS)) >= 0);
	CHECK(frame_at(C_READ_CALL, sizeof(C_READ_CALL)) >= 0);
	CHECK(frame_at(C_READ_MSG, sizeof(C_READ_MSG)) >= 0);

	feed(C_CALL, sizeof(C_CALL));
	CHECK(G_RIG.st.dv.rx_valid && strcmp(G_RIG.st.dv.rx_call, "PI1UTR  ") == 0);
	CHECK(strcmp(G_RIG.st.dv.rx_note, "ECHO") == 0 && strcmp(G_RIG.st.dv.rx_ur, "CQCQCQ  ") == 0);
	CHECK(strcmp(G_RIG.st.dv.rx_r1, "PI1UTR G") == 0 && strcmp(G_RIG.st.dv.rx_r2, "PI1UTR B") == 0);
	CHECK(G_RIG.st.dv.rx_flags == 0 && G_RIG.st.dv.rx_seq == 1);
	feed(C_CALL, sizeof(C_CALL));
	CHECK(G_RIG.st.dv.rx_seq == 1);	/* the same caller */
	CHECK(!G_RIG.st.dv.rx_seen);	/* the first read: heard before the connect, when not known */
	feed(C_MSG, sizeof(C_MSG));
	CHECK(G_RIG.st.dv.rx_msg_valid && strcmp(G_RIG.st.dv.rx_msg, "Hello from Amsterdam") == 0);
	feed(C_STATUS, sizeof(C_STATUS));
	CHECK(G_RIG.st.dv.rx_status.valid && G_RIG.st.dv.rx_status.value == 0x50);
	CHECK(G_RIG.st.dv.rx_seen);	/* voice + signal: received now */

	// A new caller after the first read is seen too (fresh state: no status read yet)
	G_RIG.st.dv.rx_seen = false;
	{
		uint8_t other[sizeof(C_CALL)];

		memcpy(other, C_CALL, sizeof(other));
		other[14] = 'X';	/* PI1UTX */
		feed(other, sizeof(other));
		CHECK(G_RIG.st.dv.rx_seq == 2 && G_RIG.st.dv.rx_seen);
		feed(C_CALL, sizeof(C_CALL));	/* back to PI1UTR for what follows */
		G_RIG.st.dv.rx_seq = 1;
	}

	// FF: nothing heard since the rig was switched on (Icom's CI-V reference)
	{
		static const uint8_t C_NONE[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x20, 0x00, 0x02, 0xff, 0xfd };
		static const uint8_t C_NO_MSG[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x20, 0x01, 0x02, 0xff, 0xfd };

		feed(C_NONE, sizeof(C_NONE));
		CHECK(!G_RIG.st.dv.rx_valid);
		feed(C_NO_MSG, sizeof(C_NO_MSG));
		CHECK(!G_RIG.st.dv.rx_msg_valid);
		feed(C_CALL, sizeof(C_CALL));
		CHECK(G_RIG.st.dv.rx_valid && G_RIG.st.dv.rx_seq == 2);
	}

	// Addition 70: the GPS position (20 03 02; 02 00 the IC-9700 refused, 2026-12-16) and GPS
	// message (20 04 02) read in DV and decoded, the position with or without the data number 00
	{
		static const uint8_t C_READ_GPS[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x20, 0x03, 0x02, 0xfd };
		static const uint8_t C_READ_GPSM[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x20, 0x04, 0x02, 0xfd };
		static const uint8_t C_GPS[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x20, 0x03, 0x02, 0x00,
			'P', 'A', '3', 'X', 'Y', 'Z', '-', '7', ' ', '/', '>',
			0x52, 0x05, 0x12, 0x30, 0x01, 0x00, 0x05, 0x07, 0x45, 0x60, 0x01,
			0x00, 0x01, 0x23, 0x00, 0x00, 0x90, 0x00, 0x01, 0x05,
			0x20, 0x26, 0x12, 0x11, 0x21, 0x59, 0x51, 0x05, 0x02, 0x03, 0x00, 0xfd };
		static const uint8_t C_GPSM[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x20, 0x04, 0x02,
			'P', 'A', '3', 'X', 'Y', 'Z', '-', '7', ' ', 'm', 'o', 'b', 'i', 'l', 'e', ' ', 'U', 't', 'r', 'e', 'c', 'h', 't', 0xfd };
		static const uint8_t C_NO_GPS[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x20, 0x03, 0x02, 0xff, 0xfd };

		G.n = 0;
		for (ticks = 0; ticks < 800; ticks++)
			tick_n(1, &t);
		CHECK(frame_at(C_READ_GPS, sizeof(C_READ_GPS)) >= 0);
		CHECK(frame_at(C_READ_GPSM, sizeof(C_READ_GPSM)) >= 0);
		feed(C_GPS, sizeof(C_GPS));
		CHECK(G_RIG.st.dv.gps_valid && strcmp(G_RIG.st.dv.gps_call, "PA3XYZ-7") == 0);
		CHECK(strcmp(G_RIG.st.dv.gps_locator, "JO22NC") == 0 && G_RIG.st.dv.gps_course == 90);
		CHECK(strcmp(G_RIG.st.dv.gps_time, "2026-12-11 21:59:51") == 0);
		feed(C_GPSM, sizeof(C_GPSM));
		CHECK(G_RIG.st.dv.gps_msg_valid && strcmp(G_RIG.st.dv.gps_msg, "mobile Utrecht") == 0);
		CHECK(strcmp(G_RIG.st.dv.gps_msg_call, "PA3XYZ-7") == 0);
		{
			// The IC-9700: a call and FF, no message (trace 2026-12-12)
			static const uint8_t C_GPSM_FF[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x20, 0x04, 0x02,
				0x50, 0x44, 0x30, 0x54, 0x56, 0x41, 0x20, 0x20, 0x20, 0xff, 0xfd };

			feed(C_GPSM_FF, sizeof(C_GPSM_FF));
			CHECK(G_RIG.st.dv.gps_msg_valid && strcmp(G_RIG.st.dv.gps_msg_call, "PD0TVA") == 0 && G_RIG.st.dv.gps_msg[0] == '\0');
		}
		{
			// The same position without the data number 00
			static const uint8_t C_GPS_NO00[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x20, 0x03, 0x02,
				'P', 'J', '4', 'N', 'X', '-', '2', ' ', ' ', '/', '>',
				0x12, 0x09, 0x63, 0x40, 0x01, 0x00, 0x68, 0x12, 0x93, 0x40, 0x00,
				0x00, 0x01, 0x23, 0x00, 0x00, 0x90, 0x00, 0x01, 0x05,
				0x20, 0x26, 0x12, 0x16, 0x19, 0x20, 0x07, 0x05, 0x02, 0x03, 0x00, 0xfd };

			feed(C_GPS_NO00, sizeof(C_GPS_NO00));
			CHECK(G_RIG.st.dv.gps_valid && strcmp(G_RIG.st.dv.gps_call, "PJ4NX-2") == 0);
			CHECK(G_RIG.st.dv.gps_lat > 12.15 && G_RIG.st.dv.gps_lat < 12.17 && G_RIG.st.dv.gps_lon < -68.2);
		}
		feed(C_NO_GPS, sizeof(C_NO_GPS));
		CHECK(!G_RIG.st.dv.gps_valid);

		// Addition 71: the own position read in DV (23 00, no argument) and decoded
		{
			static const uint8_t C_READ_MY[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x23, 0x00, 0xfd };
			static const uint8_t C_MY[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x23, 0x00,
				0x02, 0x30, 0x00, 0x00, 0x01, 0x00, 0x05, 0x07, 0x45, 0x60, 0x01,
				0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
				0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xfd };

			CHECK(frame_at(C_READ_MY, sizeof(C_READ_MY)) >= 0);
			feed(C_MY, sizeof(C_MY));
			CHECK(G_RIG.st.dv.my_pos_valid && G_RIG.st.dv.my_lat > 2.49 && G_RIG.st.dv.my_lat < 2.51);
			CHECK(G_RIG.st.dv.my_lon > 5.12 && G_RIG.st.dv.my_lon < 5.13);	/* 02 30.000N: not taken for an echo */
		}
	}

	// Refused (FA) while one is out: no refusal counted
	for (int k = 0; k < 6; k++) {
		G_RIG.dvrx_pending = 1;
		feed(C_NG, sizeof(C_NG));
	}
	CHECK(!G_RIG.st.refusing.valid || G_RIG.st.refusing.value == 0);
}

//
// 2026-12-12 (IC-9700 trace): a memory write selects the channel, goes back to VFO mode
// and then writes (08 00 47, 07, 09); no bare 08 read-back (it means "memory mode"); a
// clear ends in VFO mode too (08 00 47, 0B, 07)
//

static void test_memory_write_vfo(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_SEL47[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x08, 0x00, 0x47, 0xfd };
	static const uint8_t C_BARE08[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x08, 0xfd };
	static const uint8_t C_VFO[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x07, 0xfd };
	static const uint8_t C_MW[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x09, 0xfd };
	static const uint8_t C_MC[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x0b, 0xfd };
	int64_t t = 0;
	int sel;
	int vfo;
	int mw;
	int mc;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps);
	tick_n(400, &t);

	G.n = 0;
	CHECK(rig_memory_action(&G_RIG, 47, "Memory Write") == 0);
	tick_n(100, &t);
	sel = frame_at(C_SEL47, sizeof(C_SEL47));
	vfo = frame_at(C_VFO, sizeof(C_VFO));
	mw = frame_at(C_MW, sizeof(C_MW));
	CHECK(sel >= 0 && vfo > sel && mw > vfo);
	CHECK(frame_at(C_BARE08, sizeof(C_BARE08)) < 0);

	G.n = 0;
	CHECK(rig_memory_action(&G_RIG, 47, "Memory Clear") == 0);
	tick_n(100, &t);
	sel = frame_at(C_SEL47, sizeof(C_SEL47));
	mc = frame_at(C_MC, sizeof(C_MC));
	vfo = frame_at(C_VFO, sizeof(C_VFO));
	CHECK(sel >= 0 && mc > sel && vfo > mc);
	// Addition 85 (IC-7110 manual): the memory mode (08 alone) between the select and the clear
	CHECK(frame_at(C_BARE08, sizeof(C_BARE08)) > sel && frame_at(C_BARE08, sizeof(C_BARE08)) < mc);
}

//
// 2026-12-12 (IC-9700 trace): in DR on PI1UTR (438.075 DV, DUP-, 7.6 MHz, R1 PI1UTR B) a
// WRITE stores that, not the VFO: channel 47 (holding the VFO's FM 430.125 record, as the
// trace read it) is written as a record of the current state
//

static void test_memory_write_current(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_FREQ[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x25, 0x00, 0x00, 0x50, 0x07, 0x38, 0x04, 0xfd };
	static const uint8_t C_DV[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x26, 0x00, 0x17, 0x00, 0x01, 0xfd };
	static const uint8_t C_DUP[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x0f, 0x11, 0xfd };
	static const uint8_t C_OFS[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x0c, 0x00, 0x60, 0x07, 0xfd };
	static const uint8_t C_CALLS[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x1f, 0x01,
		'C', 'Q', 'C', 'Q', 'C', 'Q', ' ', ' ', 'P', 'I', '1', 'U', 'T', 'R', ' ', 'B',
		' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', 0xfd };
	static const uint8_t C_MEM47[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x1a, 0x00, 0x02, 0x00, 0x47,
		0x00, 0x00, 0x50, 0x12, 0x30, 0x04, 0x05, 0x01, 0x00, 0x21, 0x00, 0x00, 0x07, 0x70,
		0x00, 0x07, 0x70, 0x00, 0x00, 0x23, 0x00, 0x00, 0x60, 0x01,
		'C', 'Q', 'C', 'Q', 'C', 'Q', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ',
		' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ',
		' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', 0xfd };
	int64_t t = 0;
	int at = -1;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps);
	feed(C_FREQ, sizeof(C_FREQ));
	feed(C_DV, sizeof(C_DV));
	feed(C_DUP, sizeof(C_DUP));
	feed(C_OFS, sizeof(C_OFS));
	feed(C_CALLS, sizeof(C_CALLS));
	CHECK(rig_read_memory(&G_RIG, 47) == 0);
	tick_n(50, &t);
	feed(C_MEM47, sizeof(C_MEM47));
	CHECK(G_RIG.mem[47 - G_RIG.def.mem_start].valid && !G_RIG.mem[47 - G_RIG.def.mem_start].empty);

	G.n = 0;
	CHECK(rig_write_memory_current(&G_RIG, 47) == 0);
	tick_n(100, &t);
	for (size_t i = 0; i < G.n && i < C_MAX_OUT && at < 0; i++)
		if (G.len[i] > 40 && G.f[i][4] == 0x1a && G.f[i][5] == 0x00 && G.f[i][6] == 0x02 && G.f[i][8] == 0x47)
			at = (int)i;
	CHECK(at >= 0);
	if (at >= 0) {
		const uint8_t *w = G.f[at] + 6;	/* from the group: MemFormat position 1 */

		CHECK(w[4] == 0x00 && w[5] == 0x50 && w[6] == 0x07 && w[7] == 0x38 && w[8] == 0x04);	/* 438.075 */
		CHECK(w[9] == 0x17);			/* DV */
		CHECK((w[12] >> 4) == 1 && (w[12] & 0x0f) == 1);	/* DUP-, the tone mode kept */
		CHECK(w[24] == 0x00 && w[25] == 0x60 && w[26] == 0x07);	/* 7.6 MHz */
		CHECK(memcmp(w + 27, "CQCQCQ  PI1UTR B        ", 24) == 0);	/* UR R1 R2 */
		CHECK(w[51] == ' ');			/* the channel's own name kept (blank) */
	}

	// The channel's call signs decoded from its record (UR CQCQCQ, R1 / R2 blank here)
	CHECK(strcmp(G_RIG.mem[47 - G_RIG.def.mem_start].ur, "CQCQCQ  ") == 0);

	// The echo route set (UR "       E"): the channel gets CQCQCQ, R1 / R2 as they are
	// (trace 2026-12-12: channel 48 got the echo command)
	{
		static const uint8_t C_ECHO[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x1f, 0x01,
			' ', ' ', ' ', ' ', ' ', ' ', ' ', 'E', 'P', 'I', '1', 'U', 'T', 'R', ' ', 'B',
			'P', 'I', '1', 'U', 'T', 'R', ' ', 'G', 0xfd };

		feed(C_ECHO, sizeof(C_ECHO));
		G.n = 0;
		at = -1;
		CHECK(rig_write_memory_current(&G_RIG, 47) == 0);
		tick_n(100, &t);
		for (size_t i = 0; i < G.n && i < C_MAX_OUT && at < 0; i++)
			if (G.len[i] > 40 && G.f[i][4] == 0x1a && G.f[i][5] == 0x00 && G.f[i][6] == 0x02 && G.f[i][8] == 0x47)
				at = (int)i;
		CHECK(at >= 0);
		if (at >= 0)
			CHECK(memcmp(G.f[at] + 6 + 27, "CQCQCQ  PI1UTR BPI1UTR G", 24) == 0);
	}
}

//
// Addition 68: a memory channel written with another's bytes as read, the channel number
// put in (IC-785x: 1A 00 cc cc ...; IC-9700: 1A 00 gg cc cc ...), read back; an empty one
// cleared; eight writes waiting at most
//

static void test_memory_write_raw(void)
{
	static const uint8_t C_ID_785X[] = { 0xfe, 0xfe, 0xe1, 0x8e, 0x19, 0x00, 0x8e, 0xfd };
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	// Channel 5: 14.074 MHz USB FIL1, data off, tones, name "FT8"
	static const uint8_t C_MEM5[] = { 0xfe, 0xfe, 0xe1, 0x8e, 0x1a, 0x00, 0x00, 0x05, 0x00,
		0x00, 0x40, 0x07, 0x14, 0x00, 0x01, 0x01, 0x00, 0x00, 0x08, 0x85, 0x00, 0x08, 0x85,
		'F', 'T', '8', ' ', ' ', ' ', ' ', ' ', ' ', ' ', 0xfd };
	static const uint8_t C_WRITE12[] = { 0xfe, 0xfe, 0x8e, 0xe1, 0x1a, 0x00, 0x00, 0x12, 0x00,
		0x00, 0x40, 0x07, 0x14, 0x00, 0x01, 0x01, 0x00, 0x00, 0x08, 0x85, 0x00, 0x08, 0x85,
		'F', 'T', '8', ' ', ' ', ' ', ' ', ' ', ' ', ' ', 0xfd };
	static const uint8_t C_READ12[] = { 0xfe, 0xfe, 0x8e, 0xe1, 0x1a, 0x00, 0x00, 0x12, 0xfd };
	static const uint8_t C_EMPTY[] = { 0x00, 0x07, 0xff };
	static const uint8_t C_CLEAR[] = { 0xfe, 0xfe, 0x8e, 0xe1, 0x0b, 0xfd };	/* Memory Clear (0B) */
	struct radio_memory m;
	int64_t t = 0;
	int ticks;
	int busy = 0;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_785X, sizeof(C_ID_785X));
	CHECK(G_RIG.have_caps);
	feed(C_MEM5, sizeof(C_MEM5));
	CHECK(rig_get_memory(&G_RIG, 5, &m) && !m.empty && m.raw_len == sizeof(C_MEM5) - 7);

	G.n = 0;
	CHECK(rig_write_memory_raw(&G_RIG, 12, m.raw, m.raw_len) == 0);
	for (ticks = 0; ticks < 200 && !sent(C_READ12, sizeof(C_READ12)); ticks++)
		tick_n(1, &t);
	CHECK(sent(C_WRITE12, sizeof(C_WRITE12)));
	CHECK(sent(C_READ12, sizeof(C_READ12)));

	// Empty: cleared (its select, then Memory Clear)
	G.n = 0;
	CHECK(rig_write_memory_raw(&G_RIG, 7, C_EMPTY, sizeof(C_EMPTY)) == 0);
	for (ticks = 0; ticks < 200; ticks++)
		tick_n(1, &t);
	CHECK(sent(C_CLEAR, sizeof(C_CLEAR)));

	// Eight at most waiting
	for (int i = 0; i < 9; i++)
		if (rig_write_memory_raw(&G_RIG, 20 + i, m.raw, m.raw_len) == RIG_ERR_BUSY)
			busy++;
	CHECK(busy == 1);
	CHECK(rig_write_memory_raw(&G_RIG, 0, m.raw, m.raw_len) == RIG_ERR_RANGE);

	// IC-9700: the group byte first, kept
	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	{
		static const uint8_t C_RAW[] = { 0x01, 0x00, 0x05, 0x00, 0x00, 0x00, 0x60, 0x45, 0x01, 0x05, 0x01 };
		static const uint8_t C_W7[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x1a, 0x00, 0x01, 0x00, 0x07,
			0x00, 0x00, 0x00, 0x60, 0x45, 0x01, 0x05, 0x01, 0xfd };

		G.n = 0;
		CHECK(rig_write_memory_raw(&G_RIG, 7, C_RAW, sizeof(C_RAW)) == 0);
		for (ticks = 0; ticks < 200 && !sent(C_W7, sizeof(C_W7)); ticks++)
			tick_n(1, &t);
		CHECK(sent(C_W7, sizeof(C_W7)));
	}
}


//
// Addition 74: the supply voltage and the PA current polled all along (IC-9700: Vd and Id
// Meter at Low), the current with the TX meters as well while transmitting
//

static void test_vd_id_poll(void)
{
	static const uint8_t C_ID_9700[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x19, 0x00, 0xa2, 0xfd };
	static const uint8_t C_READ_VD[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x15, 0x15, 0xfd };
	static const uint8_t C_READ_ID[] = { 0xfe, 0xfe, 0xa2, 0xe1, 0x15, 0x16, 0xfd };
	static const uint8_t C_TX_ON[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x1c, 0x00, 0x01, 0xfd };
	static const uint8_t C_VD_138[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x15, 0x15, 0x01, 0x85, 0xfd };
	int64_t t = 0;
	int rounds = 0;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_9700, sizeof(C_ID_9700));
	CHECK(G_RIG.have_caps);
	tick_n(600, &t);	/* the start-up reads */

	// Read again and again, not once: a round of 50 ticks has one at least
	for (int i = 0; i < 6; i++) {
		G.n = 0;
		tick_n(50, &t);
		if (frame_at(C_READ_VD, sizeof(C_READ_VD)) >= 0)
			rounds++;
	}
	CHECK(rounds == 6);
	CHECK(frame_at(C_READ_ID, sizeof(C_READ_ID)) >= 0);	/* the drain on receive too */

	// 13.8 V as the rig file's table has it (185)
	feed(C_VD_138, sizeof(C_VD_138));
	CHECK(G_RIG.st.meter[RADIO_METER_VD].valid && G_RIG.st.meter[RADIO_METER_VD].cal > 13.7 &&
		G_RIG.st.meter[RADIO_METER_VD].cal < 13.9);

	// Transmitting: Id with the TX meters
	feed(C_TX_ON, sizeof(C_TX_ON));
	G.n = 0;
	tick_n(50, &t);
	CHECK(frame_at(C_READ_ID, sizeof(C_READ_ID)) >= 0);

	// Back on receive: still read, at Low again
	{
		static const uint8_t C_TX_OFF[] = { 0xfe, 0xfe, 0xe1, 0xa2, 0x1c, 0x00, 0x00, 0xfd };

		feed(C_TX_OFF, sizeof(C_TX_OFF));
		tick_n(50, &t);
		G.n = 0;
		tick_n(100, &t);
		CHECK(frame_at(C_READ_ID, sizeof(C_READ_ID)) >= 0);
	}
}


//
// IC-705 supply meters as its CI-V reference has them (2026-12-13): Vd 0000 = 0 V,
// 0075 = 5 V, 0241 = 16 V; Id 0000 = 0 A, 0121 = 2 A, 0241 = 4 A. The file had the
// IC-7300's tables (a 7 V battery read about 12 V, 1 A about 10 A)
//

static void test_705_supply_cal(void)
{
	static const uint8_t C_ID_705[] = { 0xfe, 0xfe, 0xe1, 0xa4, 0x19, 0x00, 0xa4, 0xfd };
	static const uint8_t C_VD_105[] = { 0xfe, 0xfe, 0xe1, 0xa4, 0x15, 0x15, 0x01, 0x05, 0xfd };
	static const uint8_t C_ID_121[] = { 0xfe, 0xfe, 0xe1, 0xa4, 0x15, 0x16, 0x01, 0x21, 0xfd };
	int64_t t = 0;

	memset(&G, 0, sizeof(G));
	rig_init(&G_RIG, "rigs", 115200, 0, &C_EV, 0);
	tick_n(3, &t);
	feed(C_ID_705, sizeof(C_ID_705));
	CHECK(G_RIG.have_caps);
	feed(C_VD_105, sizeof(C_VD_105));
	CHECK(G_RIG.st.meter[RADIO_METER_VD].valid && fabs(G_RIG.st.meter[RADIO_METER_VD].cal - 6.99) < 0.05);
	feed(C_ID_121, sizeof(C_ID_121));
	CHECK(G_RIG.st.meter[RADIO_METER_ID].valid && fabs(G_RIG.st.meter[RADIO_METER_ID].cal - 2.0) < 0.01);
}

int main(void)
{
	test_rigfile();
	test_705_supply_cal();
	test_vd_id_poll();
	test_detect_and_poll();
	test_decode();
	test_meter_cal();
	test_scope();
	test_controls();
	test_unknown_model();
	test_selected_receiver();
	test_rx_freq();
	test_scope_controls();
	test_set_order();
	test_per_receiver();
	test_cw_settings();
	test_rx_mode();
	test_cw_voice();
	test_vox_levels();
	test_memories();
	test_memory_actions();
	test_fixed_edges();
	test_tone();
	test_slow_poll();
	test_trace();
	test_band_exchange();
	test_band_exchange_stuck();
	test_smeter_both();
	test_short_frames();
	test_memory_name();
	test_memory_edit();
	test_mw_vfo_mode();
	test_smeter_xchg();
	test_sql_status();
	test_tone_squelch();
	test_band_stack();
	test_vsc();
	test_scope_avg();
	test_agc_follows_mode();
	test_sub_polled();
	test_dup_offset();
	test_service_block();
	test_refusing();
	test_scope_data();
	test_memory_group();
	test_band_stack_tone();
	test_dv_text();
	test_dv_leaves_dr();
	test_memory_write_raw();
	test_memory_write_vfo();
	test_memory_write_current();
	test_dv_rx();
	test_band_groups();
	test_tx_dup_main();
	test_sat_mode_off();
	test_rx_settings_by_selection();
	test_swr_high();
	test_memory_groups();
	test_offset_set();
	test_width_follows_mode();
	test_band_stack_regs();

	if (G_FAILS != 0) {
		fprintf(stderr, "test_rig: %d failure(s)\n", G_FAILS);
		return EXIT_FAILURE;
	}

	return EXIT_SUCCESS;
}
