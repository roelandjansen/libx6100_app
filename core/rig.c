// SPDX-License-Identifier: GPL-3.0-or-later
//
// Rig layer: model detection, rig file, command queue, CI-V parsing.
//
// Ports of wfview main src/cachingqueue.cpp, src/radio/icomcommander.cpp,
// src/rigcommander.cpp and src/MainController.cpp,
// wfview is copyright 2017-2026 Elliott H. Liggett (W6EL) and Phil Taylor (M0VSE), GPLv3.
//
// Queue semantics (QMultiMap in wfview): per priority, a plain insert goes
// before existing items of the same priority, an insert with the cend()
// hint goes after them, and the scheduler takes the last one. Here each
// priority is an array: plain insert at the front, hinted insert at the
// back, take from the back.
//

#include "core/rig.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "core/dv.h"

//
// Decode kinds for rig file command names (wfview funcString names)
//

enum kind {
	K_NONE,
	K_FREQ_RX,		// RX Frequency: receiver byte, BCD
	K_FREQ,			// selected / get / TX freq: BCD, VFO 0
	K_FREQ_UNSEL,		// BCD, VFO 1
	K_MODE_RX,		// RX Mode: receiver byte, mode
	K_MODE,
	K_MODE_UNSEL,
	K_DATAMODE_FILTER,
	K_BCD1,
	K_BCD2,
	K_KEY_SPEED,
	K_CW_PITCH,
	K_METER,
	K_BOOL,
	K_RAW1,
	K_TRANSCEIVER_ID,
	K_FILTER_WIDTH,
	K_SCOPE_WAVE,
	K_SCOPE_MODE,
	K_SCOPE_SPAN,
	K_SCOPE_EDGE,
	K_SCOPE_HOLD,
	K_SCOPE_REF,
	K_SCOPE_SPEED,
	K_SCOPE_RX_OTHER,	// receiver byte, value ignored (VBW, RBW, center type)
	K_ANTENNA,		// addition 13: antenna, then its RX-ANT byte
	K_RIT,			// addition 13: RIT Frequency, BCD 10 / 1 Hz, 1000 / 100 Hz, sign
	K_SET_BCD1,		// addition 16: a set-only value, one BCD byte (Voice TX Memory)
	K_SEND_CW,		// addition 16: Send CW (ASCII text, FF stops)
	K_MEM_CONTENTS,		// addition 18: Memory Contents, parsed with MemFormat
	K_MEM_CH,		// addition 18: Memory Mode, the channel as two BCD bytes
	K_ACTION,		// addition 19: a set without data, never read back (Memory Write / to VFO / Clear)
	K_SCOPE_FIXED,		// addition 20: Scope Fixed Edge Freq: range, edge, low, high
	K_TONE,			// addition 22: Tone / TSQL Frequency, BCD 100 / 10 Hz, 1 / 0.1 Hz after a 00 byte
	K_DTCS,			// addition 29: DTCS Code/Polarity: polarity (TX, RX nibbles), 0 hundreds, tens / units
	K_DV_TEXT,		// addition 63: D-STAR MY / UR R1 R2 / TX message, text (1F 00-02)
	K_DV_RX,		// addition 69: D-STAR received: call signs, message, status (20 00-02)
	K_BAND_STACK,		// addition 39: Band Stacking Reg: band, register, freq, mode, filter, data / tone
	K_FREQ_OFFSET,		// addition 44: Read Freq Offset (0C): the duplex offset, BCD 100 Hz .. 10 MHz
	K_FREQ_OFFSET_SET,	// addition 55: Send Freq Offset (0D): set the duplex offset, Hz in 100 Hz steps
	K_IGNORE
};

struct kind_entry {
	const char *name;
	enum kind kind;
	size_t field;		// offsetof radio_state radio_value, or meter index for K_METER
	size_t rx_field;	// addition 13: offsetof radio_rx radio_value + 1, 0 none (per receiver)
};

#define F(m) offsetof(struct radio_state, m)
#define R(m) (offsetof(struct radio_rx, m) + 1)

static const struct kind_entry C_KINDS[] = {
	{ "RX Frequency", K_FREQ_RX, 0, 0 },
	{ "Freq (TRX)", K_FREQ, 0, 0 },
	{ "Freq Get", K_FREQ, 0, 0 },
	{ "Selected Freq", K_FREQ, 0, 0 },
	{ "TX Freq", K_FREQ, 0, 0 },
	{ "Unselected Freq", K_FREQ_UNSEL, 0, 0 },
	{ "RX Mode", K_MODE_RX, 0, 0 },
	{ "Mode (TRX)", K_MODE, 0, 0 },
	{ "Mode Get", K_MODE, 0, 0 },
	{ "Selected Mode", K_MODE, 0, 0 },
	{ "Unselected Mode", K_MODE_UNSEL, 0, 0 },
	{ "Data Mode Filter", K_DATAMODE_FILTER, 0, 0 },

	{ "Tuning Step", K_BCD1, F(tuning_step), 0 },
	{ "Attenuator Status", K_BCD1, F(attenuator), R(attenuator) },
	{ "AGC Status", K_BCD1, F(agc), R(agc) },
	{ "Preamp Status", K_BCD1, F(preamp), R(preamp) },
	{ "Break-In Status", K_BCD1, F(break_in), 0 },
	{ "Tuner/ATU Status", K_BCD1, F(tuner), 0 },
	{ "VFO Dual Watch", K_BCD1, F(dual_watch), 0 },
	{ "Satellite Mode", K_BCD1, F(sat_mode), 0 },		/* addition 48 */
	{ "VFO Main/Sub Band", K_BCD1, F(rx_selected), 0 },
	{ "Scope Main/Sub", K_BCD1, F(scope_rx), 0 },
	{ "Scope Single/Dual", K_BCD1, F(scope_dual), 0 },
	{ "Scope On/Off", K_BOOL, F(scope_on), 0 },
	{ "Scope Data Output", K_BOOL, F(scope_output), 0 },
	{ "Split/Duplex", K_RAW1, F(split), 0 },

	{ "AF Gain", K_BCD2, F(af_gain), R(af_gain) },
	{ "RF Gain", K_BCD2, F(rf_gain), R(rf_gain) },
	{ "Squelch", K_BCD2, F(squelch), R(squelch) },
	{ "NR Level", K_BCD2, F(nr_level), R(nr_level) },
	{ "PBT Inner", K_BCD2, F(pbt_inner), R(pbt_inner) },
	{ "PBT Outer", K_BCD2, F(pbt_outer), R(pbt_outer) },
	{ "RF Power", K_BCD2, F(rf_power), 0 },
	{ "Mic Gain", K_BCD2, F(mic_gain), 0 },
	{ "NB Level", K_BCD2, F(nb_level), R(nb_level) },
	{ "Monitor Gain", K_BCD2, F(monitor_gain), 0 },
	{ "Vox Gain", K_BCD2, F(vox_gain), 0 },		/* addition 17 */
	{ "Anti-Vox Gain", K_BCD2, F(anti_vox), 0 },	/* addition 17 */
	{ "Key Speed", K_KEY_SPEED, F(key_speed), 0 },
	{ "CW Pitch", K_CW_PITCH, F(cw_pitch), 0 },

	{ "S Meter", K_METER, RADIO_METER_S, 0 },
	{ "Center Meter", K_METER, RADIO_METER_CENTER, 0 },
	{ "Power Meter", K_METER, RADIO_METER_POWER, 0 },
	{ "SWR Meter", K_METER, RADIO_METER_SWR, 0 },
	{ "ALC Meter", K_METER, RADIO_METER_ALC, 0 },
	{ "Comp Meter", K_METER, RADIO_METER_COMP, 0 },
	{ "Vd Meter", K_METER, RADIO_METER_VD, 0 },
	{ "Id Meter", K_METER, RADIO_METER_ID, 0 },

	{ "Noise Blanker", K_BOOL, F(noise_blanker), R(noise_blanker) },
	{ "Noise Reduction", K_BOOL, F(noise_reduction), R(noise_reduction) },
	{ "Auto Notch", K_BOOL, F(auto_notch), R(auto_notch) },
	{ "Compressor Status", K_BOOL, F(compressor), 0 },
	{ "Monitor Status", K_BOOL, F(monitor), 0 },
	{ "Vox Status", K_BOOL, F(vox), 0 },
	{ "Dial Lock Status", K_BOOL, F(dial_lock), 0 },
	{ "Overflow Status", K_BOOL, F(overflow), 0 },
	{ "Transceiver Status", K_BOOL, F(transmit), 0 },

	{ "Transceiver ID", K_TRANSCEIVER_ID, 0, 0 },
	{ "Filter Width", K_FILTER_WIDTH, F(filter_width), R(filter_width) },

	// Addition 13 (2026-11-28): the other receiver controls of RS-BA1 / the IC-7610,
	// decoded (and so settable); per receiver where the rig file marks them Command29
	{ "Filter Shape", K_BCD1, F(filter_shape), R(filter_shape) },
	{ "Roofing Filter", K_BCD1, F(roofing), R(roofing) },	/* addition 95: 16 55, IC-785x and 7600 */
	{ "Antenna", K_ANTENNA, F(antenna), R(antenna) },
	{ "RX Antenna", K_BCD1, F(rx_antenna), R(rx_antenna) },
	{ "Manual Notch", K_BCD1, F(manual_notch), R(manual_notch) },
	{ "Notch Filter", K_BCD2, F(notch_pos), R(notch_pos) },
	{ "Audio Peak Filter", K_BCD1, F(apf), R(apf) },
	{ "APF Type Level", K_BCD2, F(apf_level), R(apf_level) },
	{ "Twin Peak Filter", K_BCD1, F(twin_peak), R(twin_peak) },
	{ "DIGI-Sel Status", K_BCD1, F(digisel), R(digisel) },
	{ "DIGI-SEL Shift", K_BCD2, F(digisel_shift), R(digisel_shift) },
	{ "VSC Status", K_BCD1, F(vsc), R(vsc) },			/* addition 40 */
	{ "IP Plus Status", K_BCD1, F(ip_plus), R(ip_plus) },
	{ "AF Mute Status", K_BCD1, F(af_mute), R(af_mute) },
	{ "Various Squelch", K_BOOL, F(sql_open), R(sql_open) },
	{ "S Meter Sql Status", K_BOOL, F(sql_open), R(sql_open) },	/* addition 82: 15 01, busy */
	{ "Repeater Tone", K_BCD1, F(tone), R(tone) },		/* addition 22 */
	{ "Repeater TSQL", K_BCD1, F(tsql), R(tsql) },		/* addition 22 */
	{ "Tone Frequency", K_TONE, F(tone_freq), R(tone_freq) },	/* addition 22 */
	{ "TSQL Frequency", K_TONE, F(tsql_freq), R(tsql_freq) },	/* addition 23 */
	{ "Tone Squelch Type", K_BCD1, F(tone_type), R(tone_type) },	/* addition 29 */
	{ "DTCS Code/Polarity", K_DTCS, F(dtcs), R(dtcs) },		/* addition 29 */
	{ "Compressor Level", K_BCD2, F(comp_level), 0 },
	{ "SSB TX Bandwidth", K_BCD1, F(ssb_tx_bw), 0 },
	{ "XFC Status", K_BCD1, F(xfc), 0 },
	{ "RIT Status", K_BCD1, F(rit_on), 0 },
	{ "RIT TX Status", K_BCD1, F(rit_tx), 0 },
	{ "RIT Frequency", K_RIT, F(rit_hz), 0 },

	// Addition 16 (2026-11-28): CW text and the voice TX memories (Voice TX Memory is a
	// libx6100_app rig file entry: 28 00, 0 stop, 1-8 play T1-T8)
	{ "Send CW", K_SEND_CW, 0, 0 },
	{ "Voice TX Memory", K_SET_BCD1, 0, 0 },

	// Addition 18 (2026-11-28): memory channels
	{ "Memory Contents", K_MEM_CONTENTS, 0, 0 },
	{ "Memory Mode", K_MEM_CH, F(mem_channel), 0 },
	{ "Memory Write", K_ACTION, 0, 0 },		/* addition 19 */
	{ "Memory to VFO", K_ACTION, 0, 0 },		/* addition 19 */
	{ "Memory Clear", K_ACTION, 0, 0 },		/* addition 19 */
	{ "VFO Mode", K_ACTION, 0, 0 },			/* addition 67: 07, VFO mode (DR left) */
	{ "VFO Mode Select", K_ACTION, 0, 0 },		/* wfview's 07 entry: an action, never read back */

	// Addition 20 (2026-11-28): the scope during TX, the scope fixed edges
	{ "Scope During TX", K_BOOL, F(scope_during_tx), 0 },
	{ "Scope Averaging", K_BCD1, F(scope_avg), 0 },		/* addition 41 */
	{ "Scope Fixed Edge Freq", K_SCOPE_FIXED, 0, 0 },
	{ "Band Stacking Reg", K_BAND_STACK, 0, 0 },		/* addition 39 */
	{ "DV MY Call", K_DV_TEXT, 0, 0 },			/* addition 63 */
	{ "DV TX Call", K_DV_TEXT, 0, 0 },
	{ "DV TX Message", K_DV_TEXT, 0, 0 },
	{ "DV RX Call", K_DV_RX, 0, 0 },			/* addition 69 */
	{ "DV RX Message", K_DV_RX, 0, 0 },
	{ "DV RX Status", K_DV_RX, 0, 0 },
	{ "DV RX GPS", K_DV_RX, 0, 0 },			/* addition 70 */
	{ "DV RX GPS Message", K_DV_RX, 0, 0 },
	{ "GPS Position", K_DV_RX, 0, 0 },		/* addition 71: the own position, read in DV */
	{ "Read Freq Offset", K_FREQ_OFFSET, F(dup_offset), 0 },	/* addition 44 */
	{ "Send Freq Offset", K_FREQ_OFFSET_SET, 0, 0 },	/* addition 55 */

	{ "Scope Wave Data", K_SCOPE_WAVE, 0, 0 },
	{ "Scope Mode", K_SCOPE_MODE, 0, 0 },
	{ "Scope Span", K_SCOPE_SPAN, 0, 0 },
	{ "Scope Edge", K_SCOPE_EDGE, 0, 0 },
	{ "Scope Hold", K_SCOPE_HOLD, 0, 0 },
	{ "Scope Ref", K_SCOPE_REF, 0, 0 },
	{ "Scope Speed", K_SCOPE_SPEED, 0, 0 },
	{ "Scope VBW", K_SCOPE_RX_OTHER, 0, 0 },
	{ "Scope RBW", K_SCOPE_RX_OTHER, 0, 0 },
	{ "Scope Center Type", K_SCOPE_RX_OTHER, 0, 0 },
};

static const char *const C_METER_NAMES[RADIO_METER_COUNT] = {
	"S-Meter", "Center", "Power", "SWR", "ALC", "Comp", "Voltage", "Current"
};

static const struct {
	const char *name;
	enum rig_prio prio;
} C_PRIO_NAMES[] = {
	{ "None", RIG_PRIO_NONE }, { "Immediate", RIG_PRIO_IMMEDIATE }, { "Highest", RIG_PRIO_HIGHEST },
	{ "High", RIG_PRIO_HIGH }, { "Medium High", RIG_PRIO_MEDIUM_HIGH }, { "Medium", RIG_PRIO_MEDIUM },
	{ "Medium Low", RIG_PRIO_MEDIUM_LOW }, { "Low", RIG_PRIO_LOW }, { "Lowest", RIG_PRIO_LOWEST },
};

static const struct kind_entry *kind_of(const char *name)
{
	size_t i;

	for (i = 0; i < sizeof(C_KINDS) / sizeof(C_KINDS[0]); i++) {
		if (strcmp(C_KINDS[i].name, name) == 0)
			return &C_KINDS[i];
	}

	return NULL;
}

//
// BCD helpers (icomcommander.cpp)
//

static int bcd1(uint8_t in)
{
	return (in & 0x0f) + ((in & 0xf0) >> 4) * 10;
}

static int bcd2(uint8_t hundreds, uint8_t tensunits)
{
	return (hundreds & 0x0f) * 100 + ((tensunits & 0xf0) >> 4) * 10 + (tensunits & 0x0f);
}

static int bcd_uint(uint8_t hundreds, uint8_t tensunits)
{
	return ((hundreds & 0xf0) >> 4) * 1000 + bcd2(hundreds, tensunits);
}

static uint64_t bcd_freq(const uint8_t *p, size_t n)
{
	uint64_t v = 0;
	uint64_t m = 1;
	size_t i;

	for (i = 0; i < n; i++) {
		v += (uint64_t)(p[i] & 0x0fu) * m;
		m *= 10;
		v += (uint64_t)((p[i] & 0xf0u) >> 4) * m;
		m *= 10;
	}

	return v;
}

//
// parseFrequency(data, lastPosition) for Scope Span: 3 = MHz byte index
//

static uint64_t parse_frequency(const uint8_t *d, size_t len, size_t last)
{
	uint64_t hz = 0;

	if (len <= last)
		return 0;
	if (len > last + 2) {
		hz += (uint64_t)(d[last + 2] & 0x0fu) * 1000000000ull;
		hz += (uint64_t)((d[last + 2] & 0xf0u) >> 4) * 10000000000ull;
	}
	if (len > last + 1) {
		hz += (uint64_t)(d[last + 1] & 0x0fu) * 100000000ull;
		hz += (uint64_t)((d[last + 1] & 0xf0u) >> 4) * 1000000000ull;
	}
	hz += (uint64_t)(d[last] & 0x0fu) * 1000000ull;
	hz += (uint64_t)((d[last] & 0xf0u) >> 4) * 10000000ull;
	hz += (uint64_t)(d[last - 1] & 0x0fu) * 10000ull;
	hz += (uint64_t)((d[last - 1] & 0xf0u) >> 4) * 100000ull;
	hz += (uint64_t)(d[last - 2] & 0x0fu) * 100ull;
	hz += (uint64_t)((d[last - 2] & 0xf0u) >> 4) * 1000ull;
	hz += (uint64_t)(d[last - 3] & 0x0fu);
	hz += (uint64_t)((d[last - 3] & 0xf0u) >> 4) * 10ull;
	return hz;
}

static uint8_t bcd_encode_char(int v)
{
	return (uint8_t)(((v / 10) % 10) << 4 | (v % 10));
}

//
// Meter calibration (rigcommander.cpp getMeterCal)
//

static double meter_cal(const struct rig_def *d, int meter, int value, bool *red)
{
	const char *name = C_METER_NAMES[meter];
	const struct rig_meter *prev = NULL;
	size_t i;

	*red = false;

	for (i = 0; i < d->n_meters; i++) {
		const struct rig_meter *m = &d->meters[i];

		if (strcmp(m->meter, name) != 0)
			continue;
		if (value <= m->rig_val) {
			*red = m->red_line;
			if (prev == NULL || value == m->rig_val)
				return m->actual;
			return m->actual - ((double)(m->rig_val - value) * (m->actual - prev->actual)) /
				(double)(m->rig_val - prev->rig_val);
		}
		prev = m;
	}

	if (prev != NULL) {
		*red = prev->red_line;
		return prev->actual;
	}

	return (double)value;
}

//
// Queue
//

static bool item_eq(const struct rig_item *a, const struct rig_item *b)
{
	return a->cmd == b->cmd && a->receiver == b->receiver && a->recurring == b->recurring &&
		a->has_value == b->has_value;
}

static enum rig_prio recurring_prio(const struct rig *r, int cmd, uint8_t receiver)
{
	size_t p;
	size_t i;

	for (p = 0; p < RIG_PRIO_COUNT; p++) {
		for (i = 0; i < r->q[p].n; i++) {
			const struct rig_item *it = &r->q[p].items[i];

			if (it->cmd == cmd && it->receiver == receiver && it->recurring)
				return (enum rig_prio)p;
		}
	}

	return RIG_PRIO_NONE;
}

static void slot_insert(struct rig_queue_slot *s, const struct rig_item *it, bool at_back)
{
	if (s->n == RIG_QUEUE_MAX)
		return;

	if (at_back) {
		s->items[s->n++] = *it;
	} else {
		memmove(&s->items[1], &s->items[0], s->n * sizeof(s->items[0]));
		s->items[0] = *it;
		s->n++;
	}
}

// Addition 12 (2026-11-28, not in wfview): a set at Immediate goes ahead of the
// reads waiting there, behind the sets already waiting, so sets keep their order.
// wfview serves Immediate oldest first, so a set made in the first seconds waited
// for the hundred or so start-up reads (some 2.5 s at 25 ms a tick)
static void slot_insert_set(struct rig_queue_slot *s, const struct rig_item *it)
{
	size_t at = s->n;

	if (s->n == RIG_QUEUE_MAX)
		return;
	while (at > 0 && s->items[at - 1].has_value)
		at--;
	memmove(&s->items[at + 1], &s->items[at], (s->n - at) * sizeof(s->items[0]));
	s->items[at] = *it;
	s->n++;
}

static void slot_remove_equal(struct rig_queue_slot *s, const struct rig_item *it)
{
	size_t i = 0;

	while (i < s->n) {
		if (item_eq(&s->items[i], it)) {
			memmove(&s->items[i], &s->items[i + 1], (s->n - i - 1) * sizeof(s->items[0]));
			s->n--;
		} else {
			i++;
		}
	}
}

//
// queue->del(func, receiver) as wfview: the recurring entries of a command, from every
// priority
//

static void queue_del(struct rig *r, int cmd, uint8_t receiver)
{
	size_t p;
	size_t i;

	if (cmd < 0)
		return;

	for (p = 0; p < RIG_PRIO_COUNT; p++) {
		struct rig_queue_slot *s = &r->q[p];

		i = 0;
		while (i < s->n) {
			if (s->items[i].recurring && s->items[i].cmd == cmd && s->items[i].receiver == receiver) {
				memmove(&s->items[i], &s->items[i + 1], (s->n - i - 1) * sizeof(s->items[0]));
				s->n--;
			} else {
				i++;
			}
		}
	}
}

void rig_queue_add(struct rig *r, enum rig_prio prio, const struct rig_item *in, bool unique)
{
	struct rig_item it = *in;

	// checkCommandAvailable: unknown to the rig file means not added
	if (r->have_caps && it.cmd < 0)
		return;
	if (!r->have_caps && it.cmd != RIG_CMD_ID)
		return;

	if (it.recurring && recurring_prio(r, it.cmd, it.receiver) == prio)
		return;
	if (it.recurring && prio == RIG_PRIO_IMMEDIATE)
		return;

	if (unique)
		slot_remove_equal(&r->q[prio], &it);

	// A recurring add also queues an immediate get (not for Transceiver ID)
	if (it.recurring && it.cmd != RIG_CMD_ID &&
			!(it.cmd >= 0 && r->kind[it.cmd] == K_TRANSCEIVER_ID)) {
		struct rig_item now = it;

		now.recurring = false;
		now.has_value = false;
		slot_insert(&r->q[RIG_PRIO_IMMEDIATE], &now, true);
	}

	if (prio == RIG_PRIO_IMMEDIATE && it.has_value)
		slot_insert_set(&r->q[prio], &it);
	else
		slot_insert(&r->q[prio], &it, false);
}

static void queue_clear(struct rig *r)
{
	size_t p;

	for (p = 0; p < RIG_PRIO_COUNT; p++)
		r->q[p].n = 0;
}

int rig_cmd_index(const struct rig *r, const char *type)
{
	size_t i;

	for (i = 0; i < r->def.n_cmds; i++) {
		if (strcmp(r->def.cmds[i].type, type) == 0)
			return (int)i;
	}

	return -1;
}

static void add_named(struct rig *r, enum rig_prio prio, const char *type, bool recurring,
		uint8_t receiver, bool has_value, int value)
{
	struct rig_item it;

	it.cmd = rig_cmd_index(r, type);
	it.receiver = receiver;
	it.recurring = recurring;
	it.has_value = has_value;
	it.value = value;
	it.range_check = has_value;
	it.arg = false;
	it.vlen = 0;
	if (has_value) {
		it.val[0] = bcd_encode_char(value);
		it.vlen = 1;
	}
	rig_queue_add(r, prio, &it, false);
}

//
// The scope's data (27 00 rows). Addition 94 (2026-12-25): only while the client wants it
// (rig_set_scope_data; on by default). Not wanted: 27 11 00, the rig sends no rows; its own
// scope (27 10) is left as it is
//

static void scope_data_start(struct rig *r)
{
	// Addition 12: the scope switched on and its data output asked for at Immediate,
	// ahead of the start-up reads (wfview: High, the rows came some four seconds
	// in); the recurring Scope On/Off stays until the first row, as wfview
	r->scope_seen = false;
	if (!r->st.refusing.valid || r->st.refusing.value == 0)	/* else refuse_set, once it answers */
		add_named(r, RIG_PRIO_HIGH, "Scope On/Off", true, 0, true, 1);
	add_named(r, RIG_PRIO_IMMEDIATE, "Scope On/Off", false, 0, true, 1);
	add_named(r, RIG_PRIO_IMMEDIATE, "Scope Data Output", false, 0, true, 1);
}

static void scope_data_stop(struct rig *r)
{
	queue_del(r, rig_cmd_index(r, "Scope On/Off"), 0);	/* the recurring one */
	add_named(r, RIG_PRIO_IMMEDIATE, "Scope Data Output", false, 0, true, 0);
}

void rig_set_scope_data(struct rig *r, bool on)
{
	if (r->scope_want == on)
		return;
	r->scope_want = on;
	if (!r->st.rig_valid || !r->def.has_spectrum)
		return;		/* no rig file yet: load does it */
	if (on)
		scope_data_start(r);
	else
		scope_data_stop(r);
}

//
// Addition 42 (2026-12-02, not in wfview): the values an Icom keeps per mode (AGC, the
// filter's width and shape), read again for a receiver whose mode changed (on the rig,
// or set by a client): the rig switches them with the mode, the client showed the old
// mode's until a slow poll came round (AGC: Medium Low, MAIN's only). Unique: a mode
// changed again before the read went out reads once. Receiver 1 only on a Command29 rig
//

// A one-off read of a command the rig file can get, at Immediate, unique (receiver 0)
static void read_named(struct rig *r, const char *type)
{
	const int cmd = rig_cmd_index(r, type);
	struct rig_item it;

	if (cmd < 0 || !r->def.cmds[cmd].get)
		return;
	memset(&it, 0, sizeof(it));
	it.cmd = cmd;
	rig_queue_add(r, RIG_PRIO_IMMEDIATE, &it, true);
}

// Addition 45: the duplex offset is the selected band's (an IC-9700 trace: 600 kHz with
// MAIN on 2 m selected, 1.6 MHz with SUB on 70 cm): read again when the selection or
// the selected receiver's band changes, while duplex is on
static void read_dup_offset(struct rig *r)
{
	if (r->st.split.valid && (r->st.split.value == 0x11 || r->st.split.value == 0x12))
		read_named(r, "Read Freq Offset");
}

static bool sub_is_selected(const struct rig *r);	/* addition 27, below */
static void dv_text(char *out, size_t size, const uint8_t *d, size_t n);	/* addition 63, below */

// Addition 46: the TX band's duplex and offset follow the selected band's while MAIN is
// selected (the IC-9700 transmits on MAIN with MAIN's duplex; with SUB selected 0F / 0C
// answer for SUB). Rigs without the band exchange: always
static void tx_dup_follow(struct rig *r)
{
	if (r->xchg_capable && sub_is_selected(r))
		return;
	r->st.tx_split = r->st.split;
	r->st.tx_dup_offset = r->st.dup_offset;
}

// The rig file band a frequency is in (its first entry), -1 none
static int band_index(const struct rig *r, uint64_t hz)
{
	for (size_t i = 0; i < r->def.n_bands && i < RIG_MAX_BANDS; i++) {
		if (hz >= r->def.bands[i].start && hz <= r->def.bands[i].end)
			return (int)i;
	}
	return -1;
}

static void read_mode_values(struct rig *r, uint8_t receiver)
{
	static const char *const C_PER_MODE[] = { "AGC Status", "Filter Width", "Filter Shape", "Roofing Filter" };
	struct rig_item it;

	for (size_t i = 0; i < sizeof(C_PER_MODE) / sizeof(C_PER_MODE[0]); i++) {
		const int cmd = rig_cmd_index(r, C_PER_MODE[i]);

		if (cmd < 0 || !r->def.cmds[cmd].get)
			continue;
		if (receiver > 0 && !(r->def.has_command29 && r->def.cmds[cmd].cmd29))
			continue;
		memset(&it, 0, sizeof(it));
		it.cmd = cmd;
		it.receiver = receiver;
		rig_queue_add(r, RIG_PRIO_IMMEDIATE, &it, true);
	}
}

//
// Addition 31 (2026-11-29, not in wfview): a CI-V trace, every frame sent and received
// in hex, for what a rig answers (the IC-9700 with Dualwatch on)
//

static void trace_frame(const struct rig *r, char dir, const uint8_t *f, size_t n)
{
	if (r->trace == NULL)
		return;
	fprintf(r->trace, "civ %c", dir);
	for (size_t i = 0; i < n; i++)
		fprintf(r->trace, " %02x", f[i]);
	fputc('\n', r->trace);
	fflush(r->trace);
}

void rig_set_trace(struct rig *r, FILE *out)
{
	r->trace = out;
}

//
// Build and send one command (receiveCommand / getCommand)
//

//
// Addition 45: reads the rig refuses in FM (an IC-9700 trace: PBT 14 07 / 14 08, filter
// width 1A 03 and shape 16 56 FA while the receiver was in FM): not sent while the
// receiver they are for is in FM, WFM or DV. Sets go out as asked
//


static bool refused_in_mode(const struct rig *r, const struct rig_item *it)
{
	static const char *const C_NAMES[] = { "PBT Inner", "PBT Outer", "Filter Width", "Filter Shape" };
	const struct rig_cmd *c;
	const struct radio_mode *m;
	bool named = false;
	int ri;

	if (it->cmd < 0 || it->has_value)
		return false;
	c = &r->def.cmds[it->cmd];
	for (size_t i = 0; i < sizeof(C_NAMES) / sizeof(C_NAMES[0]); i++)
		named = named || strcmp(c->type, C_NAMES[i]) == 0;
	if (!named)
		return false;

	// The receiver: the one named on a Command29 rig, else the selected one
	if (r->def.has_command29 && c->cmd29 && it->receiver < RADIO_MAX_RX && r->st.receivers > 1)
		ri = it->receiver;
	else
		ri = r->st.rx_absolute && sub_is_selected(r) ? 1 : 0;
	m = &r->st.rx[ri].mode[0];
	return m->valid && (strcmp(m->name, "FM") == 0 || strcmp(m->name, "WFM") == 0 || strcmp(m->name, "DV") == 0);
}

//
// Addition 58 (2026-12-09, a CI-V study of IC-9700 firmware E1.50): never the service
// block, 1A D0-E7. 1A D0 is All Reset and takes no password; 1A D7 arms a write of the
// Ethernet MAC address; in adjust mode 1A E6 reads and writes the 206-byte calibration
// record, saved to EEPROM. A rig file entry in that range is not sent, whatever rig
//

static bool refuse_watched(const struct rig_cmd *c);	/* addition 59, below */

static bool service_block(const uint8_t *f, size_t n)
{
	const size_t c = n > 6 && f[4] == 0x29 ? 6 : 4;	/* past a Command29 receiver byte */

	return n > c + 2 && f[c] == 0x1a && f[c + 1] >= 0xd0 && f[c + 1] <= 0xe7;
}

static void send_item(struct rig *r, const struct rig_item *it)
{
	uint8_t f[16 + RADIO_MEM_RAW];	/* addition 68: a whole memory channel */
	size_t n = 0;
	const struct rig_cmd *c;
	int k;

	if (refused_in_mode(r, it))
		return;

	f[n++] = 0xfe;
	f[n++] = 0xfe;

	if (it->cmd == RIG_CMD_ID) {
		f[n++] = r->civ_addr;
		f[n++] = RIG_CONTROLLER_ADDR;
		f[n++] = 0x19;
		f[n++] = 0x00;
		f[n++] = 0xfd;
		trace_frame(r, '>', f, n);
		r->ev.send(r->ev.ctx, f, n);
		return;
	}

	c = &r->def.cmds[it->cmd];
	k = r->kind[it->cmd];

	if (it->has_value && it->range_check && (it->value < c->min || it->value > c->max))
		return;

	f[n++] = r->civ_addr;
	f[n++] = RIG_CONTROLLER_ADDR;

	// Addition 13 (2026-11-28): a Command29 command goes out with 29 and the receiver
	// first, as wfview (icomCommander::getCommand). Without it a two-receiver rig
	// answered and applied every per-receiver read and set for the selected receiver:
	// the SUB polls of the rig file read MAIN, a set for SUB changed MAIN
	if (r->def.has_command29 && c->cmd29) {
		f[n++] = 0x29;
		f[n++] = it->receiver;
	}

	memcpy(f + n, c->bytes, c->n);
	n += c->n;

	// Certain commands need the receiver number added
	switch (k) {
	case K_FREQ_RX: case K_MODE_RX: case K_SCOPE_MODE: case K_SCOPE_SPAN: case K_SCOPE_REF:
	case K_SCOPE_HOLD: case K_SCOPE_SPEED: case K_SCOPE_RX_OTHER: case K_SCOPE_EDGE:
		f[n++] = it->receiver;
		break;
	default:
		break;
	}

	// Addition 18: a get with an argument (Memory Contents: the channel)
	if (it->arg && !it->has_value) {
		memcpy(f + n, it->val, it->vlen);
		n += it->vlen;
	}

	if (it->has_value) {
		struct rig_item get;

		if (!c->set)
			return;
		if (k == K_MEM_CONTENTS && it->vlen == 0 && it->value >= 0 && it->value < 8 && r->memw[it->value].used) {
			// Addition 68: a channel written as the client gave it, from its slot
			memcpy(f + n, r->memw[it->value].d, r->memw[it->value].n);
			n += r->memw[it->value].n;
			r->memw[it->value].used = false;
		} else {
			memcpy(f + n, it->val, it->vlen);
			n += it->vlen;
		}

		// A set of a gettable command queues a get to read the new value back: next, ahead
		// of the reads waiting at Immediate (addition 13; it waited for the start-up reads)
		if (c->get && k != K_SCOPE_RX_OTHER && k != K_ACTION && k != K_SCOPE_FIXED && k != K_MEM_CONTENTS &&
				k != K_MEM_CH) {	/* a bare 08 is "memory mode", no read (IC-9700, trace 2026-12-12) */
			get.cmd = it->cmd;
			get.receiver = it->receiver;
			get.recurring = false;
			get.has_value = false;
			get.value = 0;
			get.range_check = false;
			get.arg = false;
			get.vlen = 0;
			slot_remove_equal(&r->q[RIG_PRIO_IMMEDIATE], &get);
			slot_insert(&r->q[RIG_PRIO_IMMEDIATE], &get, true);
		}
	}

	f[n++] = 0xfd;
	if (service_block(f, n)) {
		trace_frame(r, '!', f, n);	/* addition 58: refused, not sent */
		return;
	}
	if (!it->has_value && !it->arg && refuse_watched(c) && r->refuse_pending < 16)
		r->refuse_pending++;	/* addition 59: a read it always answers */
	trace_frame(r, '>', f, n);
	r->ev.send(r->ev.ctx, f, n);
}

//
// The receiver's frequency and mode commands, and RF power (2026-11-21: a change on the
// rig showed after seconds): polled at High at the least (addition 7)
//

static bool fast_poll(const char *command)
{
	static const char *const C_NAMES[] = { "RX Mode", "RX Frequency", "Selected Freq", "Selected Mode",
		"Unselected Freq", "Unselected Mode", "RF Power" };
	size_t i;

	for (i = 0; i < sizeof(C_NAMES) / sizeof(C_NAMES[0]); i++)
		if (strcmp(command, C_NAMES[i]) == 0)
			return true;
	return false;
}

//
// Scheduler interval (MainController.cpp)
//

static void set_interval(struct rig *r)
{
	int ms;

	if (!r->have_caps) {
		r->interval_ms = 250;
		return;
	}

	if (r->poll_ms_user > 0) {
		r->interval_ms = r->poll_ms_user;
		return;
	}

	if (r->baudrate == 0) {
		r->interval_ms = 25;
		return;
	}

	ms = (int)(9600000u / r->baudrate * 20u / 1000u);
	if (ms < 25)
		ms = 25;
	r->interval_ms = r->def.has_fd_comms ? ms : ms * 4;
}

//
// Rig ID known: load rig file, set up the initial queue (getInitialRigState)
//

static void xchg_setup(struct rig *r);	/* addition 27, below */

static void have_rig_id(struct rig *r, int model)
{
	char err[256];
	size_t i;
	uint8_t rx;

	if (rigfile_find(&r->def, r->rig_dir, model, err, sizeof(err)) != 0) {
		r->failed = true;
		if (r->ev.error != NULL)
			r->ev.error(r->ev.ctx, err);
		return;
	}

	for (i = 0; i < r->def.n_cmds; i++) {
		const struct kind_entry *k = kind_of(r->def.cmds[i].type);

		r->kind[i] = k != NULL ? (int)k->kind : K_NONE;
	}

	r->have_caps = true;
	r->st.rig_valid = true;
	r->st.model_id = model;
	memcpy(r->st.model, r->def.model, sizeof(r->st.model) < sizeof(r->def.model) ? sizeof(r->st.model) : sizeof(r->def.model));
	r->st.model[sizeof(r->st.model) - 1] = '\0';
	r->st.receivers = r->def.receivers > 0 ? r->def.receivers : 1;
	// Addition 34: on a Command29 rig 25 / 26 00 and 01 are MAIN and SUB, whichever is
	// selected (as wfview; an IC-7851 with SUB selected showed MAIN and SUB swapped)
	r->st.rx_absolute = r->def.has_command29 && r->st.receivers > 1;
	r->st.amp_max = r->def.spect_amp_max;
	set_interval(r);

	queue_clear(r);
	r->scope_seen = false;	/* Scope On/Off recurs until the first row (below) */
	r->n_slow = 0;		/* addition 25: filled with the read-once values below */
	r->slow_next = 0;
	xchg_setup(r);		/* addition 27 */
	r->dvrx_cmd[0] = rig_cmd_index(r, "DV RX Status");	/* addition 69 */
	r->dvrx_cmd[1] = rig_cmd_index(r, "DV RX Call");
	r->dvrx_cmd[2] = rig_cmd_index(r, "DV RX Message");
	r->dvrx_cmd[3] = rig_cmd_index(r, "DV RX GPS");		/* addition 70 */
	r->dvrx_cmd[4] = rig_cmd_index(r, "DV RX GPS Message");
	r->dvrx_cmd[5] = rig_cmd_index(r, "GPS Position");	/* addition 71 */
	r->dvrx_my_next_ms = 0;
	r->dvrx_step = 0;
	r->dvrx_next_ms = 0;
	r->dvrx_pending = 0;
	r->st.dv.rx_flags = -1;

	for (i = 0; i < r->def.n_periodic; i++) {
		const struct rig_periodic *p = &r->def.periodic[i];
		enum rig_prio prio = RIG_PRIO_NONE;
		size_t k;

		for (k = 0; k < sizeof(C_PRIO_NAMES) / sizeof(C_PRIO_NAMES[0]); k++) {
			if (strcmp(C_PRIO_NAMES[k].name, p->priority) == 0)
				prio = C_PRIO_NAMES[k].prio;
		}
		if (prio == RIG_PRIO_NONE)
			continue;

		// Addition 7 (2026-11-15, not in wfview): RX Mode at High at the least. At the
		// rig files' Medium it came round every several seconds (one Medium turn in 23
		// ticks, shared by some fifteen items): a mode, DATA or filter change made on the
		// rig, or on the sub (no broadcast), showed late. High: about once a second.
		// 2026-11-18: the frequencies too (the sub's has no broadcast either; its marker
		// lagged by seconds), and the IC-9700's Selected / Unselected pairs
		if (fast_poll(p->command) && prio > RIG_PRIO_HIGH)
			prio = RIG_PRIO_HIGH;

		// Addition 33 (2026-11-29, not in wfview): the S meter of every receiver on a
		// Command29 rig. The IC-785x file polls it for MAIN only (VFO=0): SUB never had one.
		// Addition 43 (2026-12-02): every receiver value the file polls for MAIN only on a
		// Command29 rig (IC-785x: P.AMP, ATT, AGC, ANT, RF Gain): SUB's showed only what a
		// client had set, never what the rig had
		const int pc = rig_cmd_index(r, p->command);
		const bool per_rx = pc >= 0 && r->def.cmds[pc].cmd29;

		if (p->vfo == -1 || (r->def.has_command29 && r->st.receivers > 1 &&
				(per_rx || strcmp(p->command, "S Meter") == 0))) {
			for (rx = 0; rx < (uint8_t)r->st.receivers; rx++)
				add_named(r, prio, p->command, true, rx, false, 0);
		} else {
			add_named(r, prio, p->command, true, (uint8_t)p->vfo, false, 0);
		}
	}

	// Addition 74 (2026-12-13): the supply voltage (Vd Meter) polled at Low, one tick in
	// 22 (about every 0.6 s on LAN), shown by the clients: a portable on an almost empty
	// battery (an IC-705 that no longer kept its WLAN up). It was read once in a while
	// (addition 30: the 5 W scale on the battery). Id Meter at Low as well (the drain on
	// receive), at Highest with the TX meters while transmitting
	{
		const int vd = rig_cmd_index(r, "Vd Meter");

		if (vd >= 0 && r->def.cmds[vd].get && recurring_prio(r, vd, 0) == RIG_PRIO_NONE)
			add_named(r, RIG_PRIO_LOW, "Vd Meter", true, 0, false, 0);
		if (rig_cmd_index(r, "Id Meter") >= 0)
			add_named(r, RIG_PRIO_LOW, "Id Meter", true, 0, false, 0);	/* the drain on RX too */
	}

	// Addition 82 (2026-12-20): the squelch status polled in its own slot, for each receiver the rig
	// addresses, so a client's RX lamp turns green while the squelch is open (RS-BA1: grey,
	// green on an open squelch). 15 01 (noise / S meter squelch: busy) where the rig file has
	// it, else 15 05 (Various Squelch). The rig files poll neither (wfview does not show it)
	{
		const char *const sql = rig_cmd_index(r, "S Meter Sql Status") >= 0 ? "S Meter Sql Status" :
			rig_cmd_index(r, "Various Squelch") >= 0 ? "Various Squelch" : NULL;
		const int sc = sql != NULL ? rig_cmd_index(r, sql) : -1;

		if (sc >= 0 && r->def.cmds[sc].get && recurring_prio(r, sc, 0) == RIG_PRIO_NONE) {
			const uint8_t n = r->def.has_command29 && r->def.cmds[sc].cmd29 && r->st.receivers > 1 ?
				(uint8_t)r->st.receivers : 1;

			for (uint8_t k = 0; k < n; k++)
				add_named(r, RIG_PRIO_SQUELCH, sql, true, k, false, 0);
		}
	}

	// The scope: its data output on, or off when the client has no use for it (addition 94)
	if (r->def.has_spectrum) {
		if (r->scope_want)
			scope_data_start(r);
		else
			scope_data_stop(r);
	}

	// Additions 5 and 6 (agreed, not in wfview): read AGC and the scope span
	// once at start-up so the UI shows real values; both are in the rig file.
	// Addition 11 (2026-11-28): Scope Ref and Scope VBW as well. wfview reads Scope
	// Ref once at Medium High; that slot is served once in 23 ticks and its
	// recurring polls rotate ahead of a one-off read, so on an IC-785x the REF
	// level showed after some ten seconds. VBW was never read. Addition 21: the CENTER type
	// too (a client's scope settings showed it unknown until set)
	// AGC first, for each receiver the rig addresses (addition 42: MAIN's only was read;
	// it is in the read-once list below as well, so SUB's changed on the rig shows too)
	{
		const int agc = rig_cmd_index(r, "AGC Status");
		const uint8_t n_agc = agc >= 0 && r->def.has_command29 && r->def.cmds[agc].cmd29 ?
			(uint8_t)r->st.receivers : 1;

		for (rx = 0; rx < n_agc; rx++)
			add_named(r, RIG_PRIO_IMMEDIATE, "AGC Status", false, rx, false, 0);
	}
	if (r->def.has_spectrum) {
		for (rx = 0; rx < (uint8_t)r->st.receivers; rx++) {
			add_named(r, RIG_PRIO_IMMEDIATE, "Scope Span", false, rx, false, 0);
			add_named(r, RIG_PRIO_IMMEDIATE, "Scope Ref", false, rx, false, 0);
			add_named(r, RIG_PRIO_IMMEDIATE, "Scope VBW", false, rx, false, 0);
			add_named(r, RIG_PRIO_IMMEDIATE, "Scope Center Type", false, rx, false, 0);	/* addition 21 */
		}
	}

	// Addition 13 (2026-11-28): the receiver values no rig file polls, read once at
	// start-up (each receiver's on a Command29 rig) so a client shows the rig's
	// settings; the ones the rig file polls come with their first poll
	{
		static const char *const C_READ_ONCE[] = {
			"AF Gain", "NR Level", "NB Level", "Filter Width", "Filter Shape", "Auto Notch",
			"Manual Notch", "Notch Filter", "Audio Peak Filter", "APF Type Level",
			"Twin Peak Filter", "DIGI-Sel Status", "DIGI-SEL Shift", "IP Plus Status",
			"AF Mute Status", "Antenna", "RX Antenna", "Compressor Level", "SSB TX Bandwidth",
			"XFC Status", "RIT Frequency", "RIT Status", "RIT TX Status",
			"Monitor Gain", "Vox Gain", "Anti-Vox Gain",	/* addition 17 */
			"Scope During TX",				/* addition 20 */
			"Repeater Tone", "Repeater TSQL", "Tone Frequency",	/* addition 22 */
			"TSQL Frequency",					/* addition 23 */
			"Tone Squelch Type", "DTCS Code/Polarity",		/* addition 29 */
			"VSC Status",						/* addition 40 */
			"Scope Averaging",					/* addition 41 */
			"AGC Status",						/* addition 42: per receiver */
			"Mic Gain", "Tuner/ATU Status",				/* addition 43: never read */
			"Read Freq Offset",					/* addition 44 */
			"DV MY Call", "DV TX Call", "DV TX Message",		/* addition 63: read only */
			"Vd Meter"	/* addition 30: the supply, a portable's 5 W on the battery */
		};
		size_t k;

		for (k = 0; k < sizeof(C_READ_ONCE) / sizeof(C_READ_ONCE[0]); k++) {
			const int cmd = rig_cmd_index(r, C_READ_ONCE[k]);
			const uint8_t n_rx = cmd >= 0 && r->def.has_command29 && r->def.cmds[cmd].cmd29 ?
				(uint8_t)r->st.receivers : 1;

			if (cmd < 0 || !r->def.cmds[cmd].get)
				continue;
			for (rx = 0; rx < n_rx; rx++) {
				if (recurring_prio(r, cmd, rx) != RIG_PRIO_NONE)
					continue;
				if (r->n_slow < RIG_SLOW_MAX) {
					r->slow[r->n_slow].cmd = cmd;
					r->slow[r->n_slow].receiver = rx;
					r->n_slow++;
				}
				add_named(r, RIG_PRIO_IMMEDIATE, C_READ_ONCE[k], false, rx, false, 0);
			}
		}
	}

	// Addition 8 (2026-11-28, not in wfview): the selected receiver polled, at High as
	// the frequencies (addition 7). No rig file polls VFO Main/Sub Band and the rig
	// sends nothing when MAIN / SUB is pressed on it: the selected and unselected
	// frequency and mode (25 00 / 25 01, rx[0] / rx[1]) then traded places with
	// rx_selected left as it was, so a client could not tell which one is MAIN.
	// Rigs with two receivers only; not added when the rig file lacks the command
	if (r->st.receivers > 1)
		add_named(r, RIG_PRIO_HIGH, "VFO Main/Sub Band", true, 0, false, 0);

	if (r->ev.changed != NULL)
		r->ev.changed(r->ev.ctx, RADIO_CHG_RIG);
}

//
// Bounded string copy between fields of the same struct (no snprintf aliasing)
//

static void copy_name(char *dst, size_t size, const char *src)
{
	size_t n = strlen(src);

	if (n >= size)
		n = size - 1;
	memmove(dst, src, n);
	dst[n] = '\0';
}

//
// Mode lookup (parseMode)
//

static void set_mode(struct rig *r, struct radio_mode *m, int reg, int data, int filter)
{
	size_t i;

	m->valid = true;
	m->reg = reg;
	m->data = data;
	m->filter = filter;
	m->num = -1;
	m->name[0] = '\0';
	m->filter_name[0] = '\0';

	for (i = 0; i < r->def.n_modes; i++) {
		if (r->def.modes[i].reg == reg) {
			m->num = r->def.modes[i].num;
			copy_name(m->name, sizeof(m->name), r->def.modes[i].name);
			break;
		}
	}
	for (i = 0; i < r->def.n_filters; i++) {
		if (r->def.filters[i].num == filter) {
			copy_name(m->filter_name, sizeof(m->filter_name), r->def.filters[i].name);
			break;
		}
	}
}

static struct radio_value *field(struct rig *r, size_t off)
{
	return (struct radio_value *)(void *)((uint8_t *)&r->st + off);
}

static void set_value(struct rig *r, size_t off, int v)
{
	struct radio_value *f = field(r, off);

	f->valid = true;
	f->value = v;
}

// The per-receiver copy of a decoded value (addition 13): the receiver byte of a
// Command29 answer; rx[0] on a one-receiver rig; none for a command the rig file does
// not mark Command29 on a two-receiver rig (it answers for the selected receiver)
static int rx_index(const struct rig *r, int cmd, uint8_t receiver)
{
	if (cmd < 0)
		return -1;
	// Addition 50 (2026-12-06): the band exchange rig (IC-9700) has no receiver byte; a
	// receiver's setting (ATT, AGC, preamp, NB, NR, ...) answers for the selected band:
	// kept for that receiver, MAIN rx[0] or SUB rx[1]. SUB's can change only while it is
	// selected, so what is kept stays right (all went to MAIN's, wfba2's SUB half had none)
	if (r->xchg_capable)
		return sub_is_selected(r) ? 1 : 0;
	if (!r->def.has_command29 || r->st.receivers < 2)
		return 0;
	if (!r->def.cmds[cmd].cmd29 || receiver >= RADIO_MAX_RX)
		return -1;
	return receiver;
}

static struct radio_value *rx_field(struct rig *r, const struct kind_entry *ke, int cmd, uint8_t receiver)
{
	const int rx = rx_index(r, cmd, receiver);

	if (ke->rx_field == 0 || rx < 0)
		return NULL;
	return (struct radio_value *)(void *)((uint8_t *)&r->st.rx[rx] + ke->rx_field - 1);
}

// A decoded value: the single field, and the receiver's own (addition 13)
static void store(struct rig *r, const struct kind_entry *ke, int cmd, uint8_t receiver, int v)
{
	struct radio_value *rv = rx_field(r, ke, cmd, receiver);

	set_value(r, ke->field, v);
	if (rv != NULL) {
		rv->valid = true;
		rv->value = v;
	}
}

// The mode of an absolute receiver (0 MAIN, 1 SUB): rx[0] / rx[1] hold the selected /
// unselected one, or MAIN / SUB themselves on a Command29 rig (addition 34)
static const struct radio_mode *receiver_mode(const struct rig *r, uint8_t receiver)
{
	const bool sub_selected = r->st.rx_selected.valid && r->st.rx_selected.value == 1;
	uint8_t slot = receiver;

	if (r->st.receivers < 2 || receiver >= RADIO_MAX_RX)
		slot = 0;
	else if (sub_selected && !r->st.rx_absolute)
		slot = (uint8_t)(1 - receiver);
	return &r->st.rx[slot].mode[0];
}

// The receiver's VBW, RBW or Center Type field for a K_SCOPE_RX_OTHER command
static struct radio_value *scope_other(struct rig *r, int cmd, uint8_t rx)
{
	const char *type;

	if (cmd < 0 || rx >= RADIO_MAX_RX)
		return NULL;
	type = r->def.cmds[cmd].type;
	if (strcmp(type, "Scope VBW") == 0)
		return &r->st.rx[rx].scope.vbw;
	if (strcmp(type, "Scope RBW") == 0)
		return &r->st.rx[rx].scope.rbw;
	if (strcmp(type, "Scope Center Type") == 0)
		return &r->st.rx[rx].scope.center_type;
	return NULL;
}

//
// parseCommand: payload after FE FE to from, FD removed
//

// Memory Contents (addition 18): the data after 1A 00, laid out by the rig file's
// MemFormat (wfview icomCommander::parseMemory; pos is 1-based in that data). An
// FF after the channel number is an empty channel. Into the table, by channel
static bool parse_memory(struct rig *r, const uint8_t *d, size_t dl)
{
	struct radio_memory m;
	size_t after = 2;	/* the byte after the channel number: FF for an empty channel */
	int idx;

	if (dl < 2)
		return false;
	memset(&m, 0, sizeof(m));
	m.channel = bcd_uint(d[0], d[1]);
	m.tone_type = -1;	/* addition 84: not in the record until a field says */
	m.duplex = -1;
	for (size_t f = 0; f < r->def.n_memfmt; f++) {
		const struct rig_memfield *mf = &r->def.memfmt[f];
		const size_t i = (size_t)mf->pos - 1;

		if (mf->spec == 'b' && i + (size_t)mf->len <= dl) {
			m.channel = mf->len == 1 ? bcd1(d[i]) : bcd_uint(d[i], d[i + 1]);
			after = i + (size_t)mf->len;
		}
		// Addition 54: the group (IC-9700: 1A 00 <group> <channel>): another group's
		// answer is not for this table
		if (mf->spec == 'a' && i + (size_t)mf->len <= dl &&
				(mf->len == 1 ? bcd1(d[i]) : bcd_uint(d[i], d[i + 1])) != r->mem_group)
			return false;
	}
	idx = m.channel - r->def.mem_start;
	if (idx < 0 || idx >= RIG_MAX_MEMORIES)
		return false;
	m.valid = true;
	m.empty = dl <= after || d[after] == 0xff;
	for (size_t f = 0; f < r->def.n_memfmt && !m.empty; f++) {
		const struct rig_memfield *mf = &r->def.memfmt[f];
		const size_t i = (size_t)mf->pos - 1;
		const size_t len = (size_t)mf->len;

		if (i + len > dl)
			break;		/* a short answer: what came */
		switch (mf->spec) {
		case 'f':
			m.freq_hz = bcd_freq(d + i, len);
			break;
		case 'g':
			m.mode_reg = bcd1(d[i]);
			break;
		case 'h':
			m.filter = bcd1(d[i]);
			break;
		case 'i':
			m.data = bcd1(d[i]);
			break;
		case 'j':	/* VHF / UHF (IC-705, 7110, 9700): duplex high, tone type low (addition 84) */
			m.duplex = (d[i] >> 4) & 0x0f;
			m.tone_type = d[i] & 0x0f;
			break;
		case 'n':
		case 'o':	/* addition 84: 00, hundreds and tens, units and tenths (88.5 Hz: 00 08 85) */
			if (len == 3) {
				const int v = bcd1(d[i + 1]) * 100 + bcd1(d[i + 2]);

				if (mf->spec == 'n')
					m.tone_tenths = v;
				else
					m.tsql_tenths = v;
			}
			break;
		case 'k':
			m.data = (d[i] >> 4) & 0x0f;
			m.tone_type = d[i] & 0x0f;	/* addition 84: HF, data high, tone type low */
			break;
		case 't':
		case 'u':
		case 'v':	/* 2026-12-12: UR, R1, R2, 8 characters */
			if (len == 8)
				dv_text(mf->spec == 't' ? m.ur : mf->spec == 'u' ? m.r1 : m.r2, sizeof(m.ur), d + i, 8);
			break;
		case 'z': {
			size_t n = len < RADIO_MEM_NAME_LEN - 1 ? len : RADIO_MEM_NAME_LEN - 1;

			for (size_t k = 0; k < n; k++)
				m.name[k] = d[i + k] >= 0x20 && d[i + k] < 0x7f ? (char)d[i + k] : ' ';
			while (n > 0 && m.name[n - 1] == ' ')
				n--;
			m.name[n] = '\0';
			break;
		}
		default:
			break;
		}
	}
	// Addition 68: as answered, for a client to write it to another channel unchanged
	m.raw_len = (uint8_t)(dl < RADIO_MEM_RAW ? dl : RADIO_MEM_RAW);
	memcpy(m.raw, d, m.raw_len);
	r->mem[idx] = m;
	r->mem_seq++;
	return true;
}

//
// Addition 59 (2026-12-09, a CI-V study of IC-9700 firmware E1.50): a rig that refuses
// what it always answers. In DV gateway terminal mode an IC-9700 answers FA to 02, 03,
// 14 0A (RF power), 14 0D, 14 12, the noise blanker and the scope's 27 1x, among others; in
// access point mode to every command. No CI-V read shows the gateway mode, so it is told
// from the refusals: C_REFUSE_RUN of those reads refused in a row with none answered.
// Level 1: some commands refused; 2: no answer with data for C_REFUSE_ALL_MS either.
// While refused the recurring Scope On/Off (it recurs until the first scope row) goes,
// so nothing is sent again and again at High; it comes back when the rig answers again
//

#define C_REFUSE_RUN		3
#define C_REFUSE_ALL_MS		3000
#define C_REFUSE_TX_MS		2000	/* refusals not counted while keyed and this long after */

static bool refuse_watched(const struct rig_cmd *c)
{
	const uint8_t a = c->n >= 1 ? c->bytes[0] : 0;
	const uint8_t b = c->n >= 2 ? c->bytes[1] : 0;

	return (c->n == 1 && (a == 0x02 || a == 0x03)) || (a == 0x14 && (b == 0x0a || b == 0x0d || b == 0x12)) ||
		(a == 0x16 && b == 0x22) || (a == 0x27 && b >= 0x10 && b <= 0x1f);
}

static void refuse_set(struct rig *r, int level)
{
	const int was = r->st.refusing.valid ? r->st.refusing.value : 0;
	const int scope = rig_cmd_index(r, "Scope On/Off");

	if (level == was)
		return;
	r->st.refusing.valid = true;
	r->st.refusing.value = level;
	r->chg_extra |= RADIO_CHG_RIG;
	if (r->trace != NULL)
		fprintf(r->trace, "rig: refusing %d (%s)\n", level,
			level == 2 ? "every command" : level == 1 ? "reads it always answers" : "answering again");
	if (scope < 0 || r->scope_seen || !r->scope_want || !r->def.has_spectrum)
		return;
	if (level > 0 && was == 0)
		queue_del(r, scope, 0);
	else if (level == 0)
		add_named(r, RIG_PRIO_HIGH, "Scope On/Off", true, 0, true, 1);
}

// An answer with data to a command of the rig file
static void refuse_answered(struct rig *r, const struct rig_cmd *c, int64_t now_ms)
{
	r->data_ms = now_ms;
	if (r->st.transmit.valid && r->st.transmit.value != 0)
		r->refuse_tx_ms = now_ms;	/* the TX meters keep coming while keyed */
	if (refuse_watched(c)) {
		if (r->refuse_pending > 0)
			r->refuse_pending--;
		r->refuse_run = 0;
		refuse_set(r, 0);
	} else if (r->st.refusing.valid && r->st.refusing.value == 2) {
		refuse_set(r, 1);
	}
}

// An NG (FA): one of the watched reads waiting, if any. Not while keyed or for 2 s after
// (2026-12-10): a rig may refuse scope reads in TX, and reads sent then are answered late
static void refuse_ng(struct rig *r, int64_t now_ms)
{
	if (r->refuse_pending <= 0)
		return;
	r->refuse_pending--;
	if (r->st.transmit.valid && r->st.transmit.value != 0)
		r->refuse_tx_ms = now_ms;
	if (r->refuse_tx_ms != 0 && now_ms - r->refuse_tx_ms < C_REFUSE_TX_MS) {
		r->refuse_run = 0;
		return;
	}
	if (++r->refuse_run >= C_REFUSE_RUN)
		refuse_set(r, now_ms - r->data_ms >= C_REFUSE_ALL_MS ? 2 : 1);
}

//
// Addition 61 (2026-12-10): where a field of the rig file's MemFormat sits in a band
// stacking register answer. The register holds the memory fields from the frequency on
// (no group, channel or name): band and register, then 'f' and what follows it, in the
// memory's order (HF rigs 16 bytes: k data / tone mode, n tone, o TSQL; the IC-9700 / 705
// / 905 i data, j duplex / tone mode, n, o, s the duplex offset, ...). The data's offset
// in d, -1 when the rig file has no such field or the answer is too short for it
//

static int bsr_field(const struct rig *r, char spec, size_t dl, int *len)
{
	int fpos = -1;

	for (size_t i = 0; i < r->def.n_memfmt; i++)
		if (r->def.memfmt[i].spec == 'f')
			fpos = r->def.memfmt[i].pos;
	if (fpos < 0)
		return -1;
	for (size_t i = 0; i < r->def.n_memfmt; i++) {
		const struct rig_memfield *m = &r->def.memfmt[i];
		const int off = 2 + m->pos - fpos;

		if (m->spec == spec && m->pos >= fpos && off + m->len <= (int)dl) {
			*len = m->len;
			return off;
		}
	}
	return -1;
}

static void bsr_tone_dup(const struct rig *r, const uint8_t *d, size_t dl, struct radio_band_stack *b)
{
	int len = 0;
	int at;

	if ((at = bsr_field(r, 'i', dl, &len)) >= 0)
		b->data = bcd1(d[at]);			/* the IC-9700's own data byte */
	if ((at = bsr_field(r, 'k', dl, &len)) >= 0) {
		b->data = (d[at] >> 4) & 0x0f;		/* HF: data high, tone mode low */
		b->tone_mode = d[at] & 0x0f;
		b->tone_valid = true;
	}
	if ((at = bsr_field(r, 'j', dl, &len)) >= 0) {
		b->duplex = (d[at] >> 4) & 0x0f;	/* duplex high, tone mode low */
		b->tone_mode = d[at] & 0x0f;
		b->tone_valid = true;
		b->dup_valid = b->duplex <= 2;
	}
	if ((at = bsr_field(r, 'n', dl, &len)) >= 0 && len == 3)
		b->tone_tenths = bcd1(d[at + 1]) * 100 + bcd1(d[at + 2]);
	if ((at = bsr_field(r, 'o', dl, &len)) >= 0 && len == 3)
		b->tsql_tenths = bcd1(d[at + 1]) * 100 + bcd1(d[at + 2]);
	if ((at = bsr_field(r, 's', dl, &len)) >= 0 && len == 3)
		b->offset_hz = (uint32_t)(bcd_freq(d + at, 3) * 100u);	/* as 0C: 100 Hz digit first */
}

// Addition 63: D-STAR text as the rig sends it: n bytes, printable ASCII kept (spaces too),
// anything else a dot
static void dv_text(char *out, size_t size, const uint8_t *d, size_t n)
{
	size_t i;

	for (i = 0; i < n && i + 1 < size; i++)
		out[i] = d[i] >= 0x20 && d[i] < 0x7f ? (char)d[i] : '.';
	out[i] = '\0';
}

static uint32_t parse_command(struct rig *r, const uint8_t *p, size_t len, uint8_t from, int64_t now_ms)
{
	const struct kind_entry *ke = NULL;
	int cmd = -1;
	size_t used = 0;
	size_t i;
	uint8_t receiver = 0;
	uint8_t vfo = 0;
	const uint8_t *d;
	size_t dl;

	if (len == 0)
		return 0;

	// Before the rig file is known only the Transceiver ID reply matters
	if (!r->have_caps) {
		if (len >= 3 && p[0] == 0x19 && p[1] == 0x00) {
			r->data_ms = now_ms;	/* addition 59: answering again, if it was not */
			r->refuse_run = 0;
			if (r->st.refusing.valid && r->st.refusing.value != 0) {
				r->st.refusing.value = 0;
				r->chg_extra |= RADIO_CHG_RIG;
			}
			r->civ_addr = from;
			have_rig_id(r, p[2]);
			return RADIO_CHG_RIG;
		}
		// Addition 59: the ID query refused (an IC-9700 in DV access point mode refuses
		// every command): no rig file yet, so no model, but the refusal shows
		if (len == 1 && p[0] == 0xfa && ++r->refuse_run >= C_REFUSE_RUN)
			refuse_set(r, 2);
		return 0;
	}

	// Addition 27: the rig's ack (FB) or NG (FA) of a band select of the exchange
	if (((r->xchg_step == 1 || r->xchg_step == 4) && (p[0] == 0xfb || p[0] == 0xfa)) ||
			(r->xchg_step == 6 && p[0] == 0xfa)) {	/* addition 49: the quiet read refused */
		r->xchg_ng = p[0] == 0xfa;
		r->xchg_due = true;
		return 0;
	}
	if (len == 1 && p[0] == 0xfa) {
		if (r->dvrx_pending > 0) {
			r->dvrx_pending--;	/* addition 69: a DV receive read refused, no refusal */
			return 0;
		}
		refuse_ng(r, now_ms);	/* addition 59 */
		return 0;
	}

	if (r->def.has_command29 && len >= 2 && p[0] == 0x29) {
		receiver = p[1];
		p += 2;
		len -= 2;
	}

	// Longest prefix match, 4 bytes down to 1
	for (used = 4; used > 0; used--) {
		if (used > len)
			continue;
		for (i = 0; i < r->def.n_cmds; i++) {
			const struct rig_cmd *c = &r->def.cmds[i];

			if (c->n == used && memcmp(c->bytes, p, used) == 0) {
				cmd = (int)i;
				break;
			}
		}
		if (cmd >= 0)
			break;
	}

	if (cmd < 0) {
		r->st.frames_unmatched++;
		return 0;
	}

	d = p + used;
	dl = len - used;
	ke = kind_of(r->def.cmds[cmd].type);
	r->st.frames_decoded++;
	refuse_answered(r, &r->def.cmds[cmd], now_ms);	/* addition 59 */

	if (ke == NULL)
		return 0;

	// Addition 27: during the band exchange the asked frequency / mode is the other
	// band's (rx[1]); any other frequency, mode or band frame is of the band selected
	// only for the moment: dropped
	// (Addition 49: not during the quiet SUB read, step 6: no band is selected for it)
	if (r->xchg_step != 0 && r->xchg_step != 6) {
		const bool sel = ke->kind == K_BCD1 && ke->field == offsetof(struct radio_state, rx_selected);

		// Addition 32: the band check's answer, not the band selected (that stays)
		if (r->xchg_step == 5 && cmd == r->xchg_band) {
			if (dl >= 1)
				r->xchg_seen = bcd1(d[0]);
			r->xchg_due = true;
			return 0;
		}
		if ((r->xchg_step == 2 && cmd == r->xchg_freq) || (r->xchg_step == 3 && cmd == r->xchg_mode)) {
			receiver = 1;
			r->xchg_due = true;
		} else if (sel || ke->kind == K_FREQ || ke->kind == K_FREQ_UNSEL || ke->kind == K_MODE ||
				ke->kind == K_MODE_UNSEL || ke->kind == K_DATAMODE_FILTER) {
			return 0;
		}
	}

	// Addition 35: on the band exchange rig 25 / 26 are MAIN's (rx[0]); the rest of the
	// frequency and mode frames (transceive 00 / 01, Freq Get / Mode Get 03 / 04) are the
	// selected band's: SUB's while it is selected
	if (r->xchg_capable && r->xchg_step == 0 && (ke->kind == K_FREQ || ke->kind == K_MODE) &&
			sub_is_selected(r) && strcmp(r->def.cmds[cmd].type, "Selected Freq") != 0 &&
			strcmp(r->def.cmds[cmd].type, "Selected Mode") != 0)
		receiver = 1;

	switch (ke->kind) {
	case K_FREQ_RX:
		if (dl < 1)
			return 0;
		receiver = d[0];
		d++;
		dl--;
		// fall through
	case K_FREQ:
	case K_FREQ_UNSEL:
		if (dl == 0 || receiver >= RADIO_MAX_RX)
			return 0;
		vfo = ke->kind == K_FREQ_UNSEL ? 1 : 0;
		{
			const uint64_t hz = bcd_freq(d, dl);
			const struct radio_rx *x = &r->st.rx[receiver];
			const int sel_slot = r->st.rx_absolute && sub_is_selected(r) ? 1 : 0;

			// Addition 45: the selected receiver on another band: that band's offset
			if (vfo == 0 && receiver == sel_slot && r->xchg_step == 0 && x->freq_valid[0] &&
					band_index(r, x->freq_hz[0]) != band_index(r, hz)) {
				read_named(r, "Split/Duplex");	/* addition 47: the band's own duplex (CHANGE) */
				read_dup_offset(r);
			}
			// Addition 49: MAIN onto SUB's band (the bands exchanged: M/S held, CHANGE)
			// means SUB took MAIN's band: SUB there at once, so its next quiet read asks
			// the right band's register
			if (r->xchg_capable && vfo == 0 && receiver == 0 && (r->xchg_step == 0 || r->xchg_step == 6) &&
					x->freq_valid[0] && r->st.rx[1].freq_valid[0] &&
					band_index(r, hz) != band_index(r, x->freq_hz[0]) &&
					band_index(r, hz) == band_index(r, r->st.rx[1].freq_hz[0])) {
				r->st.rx[1].freq_hz[0] = x->freq_hz[0];
				r->st.rx[1].mode[0] = x->mode[0];
				r->xchg_next_ms = 0;
			}
			r->st.rx[receiver].freq_hz[vfo] = hz;
		}
		r->st.rx[receiver].freq_valid[vfo] = true;
		return RADIO_CHG_FREQ;

	case K_MODE_RX:
		if (dl < 1)
			return 0;
		receiver = d[0];
		d++;
		dl--;
		// fall through
	case K_MODE:
	case K_MODE_UNSEL:
	case K_DATAMODE_FILTER: {
		struct radio_mode *m;
		int reg;
		int data;
		int filter;

		if (receiver >= RADIO_MAX_RX)
			return 0;
		vfo = ke->kind == K_MODE_UNSEL ? 1 : 0;
		m = &r->st.rx[receiver].mode[vfo];
		reg = m->reg;
		data = m->data;
		filter = m->filter;

		if (ke->kind == K_DATAMODE_FILTER) {
			if (dl < 2)
				return 0;
			filter = bcd1(d[1]);
			data = bcd1(d[0]);
		} else {
			if (dl >= 1)
				reg = bcd1(d[0]);
			if (dl == 2)
				filter = d[1];
			if (dl == 3) {
				data = d[1];
				filter = d[2];
			}
		}
		{
			const bool was_valid = m->valid;
			const int was_reg = m->reg;
			const int was_filter = m->filter;
			const int was_data = m->data;	/* USB-D has widths of its own (addition 95) */

			set_mode(r, m, reg, data, filter);

			// Addition 42: a new mode brings that mode's AGC and filter on the rig.
			// Addition 56 (2026-12-08): also the first mode known, and another filter
			// (FIL1-3 each have their width). The width (1A 03) is an index read in Hz by
			// the mode (AM in 200 Hz steps): one read before the mode was known gave an AM
			// FIL2 of 6 kHz as 2.5 kHz, the app's passband narrow until the next poll
			if ((!was_valid || was_reg != reg || was_filter != filter || was_data != data) && vfo == 0 &&
					r->xchg_step == 0)
				read_mode_values(r, receiver);
		}
		return RADIO_CHG_MODE;
	}

	case K_BCD1:
		if (dl < 1)
			return 0;

		// The active receiver changed (the app or the rig; 2026-11-15): selected and
		// unselected swap, so both receivers' frequency and mode are asked at once. RX
		// Mode is polled at medium priority only: the mode trailed the frequency
		if (ke->field == offsetof(struct radio_state, rx_selected) &&
				(!r->st.rx_selected.valid || r->st.rx_selected.value != bcd1(d[0]))) {
			uint8_t rx;

			for (rx = 0; rx < (uint8_t)r->st.receivers; rx++) {
				add_named(r, RIG_PRIO_IMMEDIATE, "RX Frequency", false, rx, false, 0);
				add_named(r, RIG_PRIO_IMMEDIATE, "RX Mode", false, rx, false, 0);
			}
			// Addition 27 / 35: on the band exchange rig rx[0] / rx[1] are MAIN / SUB
			// (25 / 26 are MAIN's whichever band is selected, an IC-9700 trace); the
			// other band is read soon
			if (r->xchg_capable)
				r->xchg_next_ms = 0;
			r->st.rx_selected.valid = true;		/* the offset read goes by the new selection */
			r->st.rx_selected.value = bcd1(d[0]);
			// Addition 46: back on MAIN, the TX band: its duplex read (0F answered SUB's)
			if (r->xchg_capable && !sub_is_selected(r))
				read_named(r, "Split/Duplex");
			read_dup_offset(r);			/* addition 45: the selected band's */
		}

		// Addition 45: on the band exchange rig (IC-9700) dual watch off is MAIN alone, SUB
		// cannot be selected (07 D1 refused): no SUB read, SUB shown off; on again, SUB read
		if (ke->field == offsetof(struct radio_state, dual_watch) && r->xchg_capable) {
			const bool off = bcd1(d[0]) == 0;

			if (r->st.sub_off && !off)
				r->xchg_next_ms = 0;
			r->st.sub_off = off;
		}
		store(r, ke, cmd, receiver, bcd1(d[0]));
		// Addition 48 (2026-12-03): satellite mode (IC-9700) turns MAIN into the downlink
		// and SUB into the TX uplink, which the clients do not handle yet: switched off at
		// once (16 5A 00)
		if (ke->field == offsetof(struct radio_state, sat_mode) && bcd1(d[0]) != 0) {
			if (r->trace != NULL)
				fprintf(r->trace, "rig: satellite mode on, switched off\n");
			(void)rig_set_value(r, "Satellite Mode", 0, 0);
		}
		// AGC per receiver too (2026-11-22): on a Command29 rig each receiver has its own and
		// its answer carries the receiver byte; the single field is whichever came last
		if (ke->field == offsetof(struct radio_state, agc) && receiver < RADIO_MAX_RX) {
			const uint8_t slot = r->xchg_capable ? (uint8_t)(sub_is_selected(r) ? 1 : 0) : receiver;	/* addition 50 */

			r->st.agc_rx[slot].valid = true;
			r->st.agc_rx[slot].value = bcd1(d[0]);
		}
		return RADIO_CHG_FLAGS;

	case K_RAW1:
		if (dl < 1)
			return 0;
		// Addition 44: duplex on, or another duplex: its offset read (the rig keeps one
		// per band, the TX frequency is the receiver's plus or minus it)
		if (ke->field == offsetof(struct radio_state, split) &&
				(!r->st.split.valid || r->st.split.value != d[0]) && (d[0] == 0x11 || d[0] == 0x12))
			read_named(r, "Read Freq Offset");
		store(r, ke, cmd, receiver, d[0]);
		if (ke->field == offsetof(struct radio_state, split))
			tx_dup_follow(r);		/* addition 46 */
		return RADIO_CHG_FLAGS;

	case K_FREQ_OFFSET:
		// Addition 44: 0C, three BCD bytes, 100 Hz digit first (the IC-9700 / IC-705 CI-V
		// manuals: Duplex Offset frequency setting)
		if (dl < 3)
			return 0;
		set_value(r, ke->field, (int)(bcd_freq(d, 3) * 100u));
		tx_dup_follow(r);			/* addition 46 */
		return RADIO_CHG_FLAGS;

	case K_BCD2:
		if (dl < 2)
			return 0;
		store(r, ke, cmd, receiver, bcd2(d[0], d[1]));
		return RADIO_CHG_LEVELS;

	case K_KEY_SPEED:
		if (dl < 2)
			return 0;
		set_value(r, ke->field, (int)((double)bcd2(d[0], d[1]) / 6.071 + 6.0 + 0.5));
		return RADIO_CHG_LEVELS;

	case K_CW_PITCH: {
		double level;

		if (dl < 2)
			return 0;
		level = (double)(uint8_t)bcd2(d[0], d[1]);
		// round((((600 / 255) * level) + 300) / 5) * 5
		set_value(r, ke->field, (int)(((600.0 / 255.0) * level + 300.0) / 5.0 + 0.5) * 5);
		return RADIO_CHG_LEVELS;
	}

	case K_METER: {
		struct radio_meter_value v;
		const int ri = ke->field == RADIO_METER_S ? rx_index(r, cmd, receiver) : -1;
		int raw;

		if (dl < 2)
			return 0;
		raw = (uint8_t)bcd2(d[0], d[1]);
		memset(&v, 0, sizeof(v));
		v.valid = true;
		v.raw = raw;
		v.cal = meter_cal(&r->def, (int)ke->field, raw, &v.red);

		// Addition 52: SWR at 3:1 or more while transmitting, readings in a row (one
		// spike does not count); the session releases PTT at 3 (SDR9700 does the same)
		if (ke->field == RADIO_METER_SWR)
			r->swr_high = r->st.transmit.valid && r->st.transmit.value != 0 && v.cal >= 3.0 ? r->swr_high + 1 : 0;

		// The S meter per receiver (addition 13): both are polled on a Command29 rig
		// (addition 33). The rig's one S meter (meter[]) only from receiver 0, as before
		// addition 33: SUB's readings put in it too made a client's single needle jump
		// between the two receivers several times a second (2026-12-02)
		// Addition 80 (2026-12-19): on a band exchange rig (IC-9700, IC-7110) 15 02 is the
		// selected band's only, and the rig has no other. The other receiver's reading was
		// kept from the last SUB read (selected for it every 3 / 15 s): with dual watch on
		// the IC-7110 SUB's needle stood still while its audio came and went. Now only the
		// selected receiver has one (not known for the other: its needle rests), and the
		// readings during a SUB read are left out (they are SUB's, a moment, and moved
		// MAIN's needle). No reading is guessed for the receiver that cannot be read
		if (r->xchg_capable && ke->field == RADIO_METER_S) {
			if ((r->xchg_step != 0 && r->xchg_step != 6) || ri < 0)	/* 6: the quiet read, MAIN stays selected */
				return 0;
			r->st.rx[ri].s_meter = v;
			r->st.rx[1 - ri].s_meter.valid = false;
			r->st.meter[ke->field] = v;
			return RADIO_CHG_METER;
		}
		if (ri >= 0)
			r->st.rx[ri].s_meter = v;
		if (ri <= 0)
			r->st.meter[ke->field] = v;
		return RADIO_CHG_METER;
	}

	case K_BOOL:
		if (dl < 1)
			return 0;

		// TX meters while transmitting (2026-11-17, as wfview's receiver widget does on
		// funcTransceiverStatus): Power, SWR, ALC and Comp at the top priority from TX on,
		// taken off at RX. The rig files poll none of them: the app showed 0 W in TX
		if (ke->field == offsetof(struct radio_state, transmit) &&
				(!r->st.transmit.valid || (r->st.transmit.value != 0) != (d[0] != 0))) {
			static const char *const C_TX_METERS[] = { "Power Meter", "SWR Meter", "ALC Meter", "Comp Meter",
				"Id Meter" };	/* addition 74: the PA current */
			size_t m;

			for (m = 0; m < sizeof(C_TX_METERS) / sizeof(C_TX_METERS[0]); m++) {
				if (d[0] != 0)
					add_named(r, RIG_PRIO_HIGHEST, C_TX_METERS[m], true, 0, false, 0);
				else
					queue_del(r, rig_cmd_index(r, C_TX_METERS[m]), 0);
				if (d[0] == 0 && strcmp(C_TX_METERS[m], "Id Meter") == 0)
					add_named(r, RIG_PRIO_LOW, "Id Meter", true, 0, false, 0);	/* back at Low (addition 74) */
			}

			// Addition 44: TX on with duplex: the offset read again (the TX frequency
			// shown is the receiver's plus or minus it)
			if (d[0] != 0 && r->st.split.valid && (r->st.split.value == 0x11 || r->st.split.value == 0x12))
				read_named(r, "Read Freq Offset");
		}
		// Addition 82: the squelch status on a band exchange rig (IC-9700, IC-7110) is the
		// selected band's only, as its S meter (addition 80): the other receiver's not known,
		// the readings during a SUB read left out
		if (ke->field == offsetof(struct radio_state, sql_open) && r->xchg_capable) {
			const int ri = rx_index(r, cmd, receiver);

			if ((r->xchg_step != 0 && r->xchg_step != 6) || ri < 0 || ri > 1)
				return 0;
			r->st.rx[1 - ri].sql_open.valid = false;
		}
		store(r, ke, cmd, receiver, d[0] != 0);
		return RADIO_CHG_FLAGS;

	case K_FILTER_WIDTH: {
		const int pass = dl >= 1 ? bcd1(d[0]) : 0;
		const struct radio_mode *m = receiver_mode(r, receiver);
		int calc;

		if (dl < 1)
			return 0;
		if (m->valid && strcmp(m->name, "AM") == 0)
			calc = 200 + pass * 200;
		else if (pass <= 10)
			calc = 50 + pass * 50;
		else
			calc = 600 + (pass - 10) * 100;
		store(r, ke, cmd, receiver, calc);
		return RADIO_CHG_MODE;
	}

	case K_ANTENNA: {
		// Antenna (addition 13): 12 aa [rr], the antenna and on the IC-7610 / 785x its
		// RX-ANT setting
		const int rx = rx_index(r, cmd, receiver);

		if (dl < 1)
			return 0;
		store(r, ke, cmd, receiver, d[0]);
		if (dl >= 2) {
			set_value(r, offsetof(struct radio_state, antenna_rx), d[1]);
			if (rx >= 0) {
				r->st.rx[rx].antenna_rx.valid = true;
				r->st.rx[rx].antenna_rx.value = d[1];
			}
		}
		return RADIO_CHG_FLAGS;
	}

	case K_DTCS: {
		// DTCS Code/Polarity (addition 29): 1B 02 [TX | RX polarity] [0 | hundreds]
		// [tens | units], kept as polarity * 1000 + code (023 normal / reverse = 1023)
		int pol;

		if (dl < 3)
			return 0;
		pol = ((d[0] >> 4) & 1) * 2 + (d[0] & 1);
		store(r, ke, cmd, receiver, pol * 1000 + bcd1(d[1]) * 100 + bcd1(d[2]));
		return RADIO_CHG_FLAGS;
	}

	case K_TONE:
		// Tone Frequency (addition 22): 1B 00 00 [100 Hz | 10 Hz] [1 Hz | 0.1 Hz], kept in
		// tenths of a Hz (88.5 Hz = 00 08 85 = 885)
		if (dl < 3)
			return 0;
		store(r, ke, cmd, receiver, bcd1(d[1]) * 100 + bcd1(d[2]));
		return RADIO_CHG_FLAGS;

	case K_RIT: {
		// RIT Frequency (addition 13): 21 00 [10 Hz | 1 Hz] [1 kHz | 100 Hz] [sign]
		int hz;

		if (dl < 2)
			return 0;
		hz = bcd1(d[1]) * 100 + bcd1(d[0]);
		if (dl >= 3 && d[2] != 0)
			hz = -hz;
		store(r, ke, cmd, receiver, hz);
		return RADIO_CHG_FLAGS;
	}

	case K_MEM_CONTENTS:
		return parse_memory(r, d, dl) ? RADIO_CHG_FLAGS : 0;

	case K_MEM_CH:
		if (dl < 2)
			return 0;
		set_value(r, ke->field, bcd_uint(d[0], d[1]));
		return RADIO_CHG_FLAGS;

	case K_SCOPE_FIXED: {
		// Addition 20: 27 1E range edge low(5) high(5), into the table
		int range;
		int edge;

		if (dl < 12)
			return 0;
		range = bcd1(d[0]);
		edge = bcd1(d[1]);
		if (range < 1 || range > RIG_MAX_EDGE_RANGES || edge < 1 || edge > 4)
			return 0;
		r->edge[range - 1][edge - 1].valid = true;
		r->edge[range - 1][edge - 1].low_hz = bcd_freq(d + 2, 5);
		r->edge[range - 1][edge - 1].high_hz = bcd_freq(d + 7, 5);
		r->edge_seq++;
		return RADIO_CHG_SCOPE_CFG;
	}

	case K_DV_TEXT: {
		// Addition 63 (2026-12-10): D-STAR text, read only for now (checked against a
		// trace before anything is set): 1F 00 MY (8) and its note (4), 1F 01 UR / R1 / R2
		// (8 each), 1F 02 the TX message (20)
		const char *type = r->def.cmds[cmd].type;

		if (strcmp(type, "DV MY Call") == 0 && dl >= 8) {
			dv_text(r->st.dv.my, sizeof(r->st.dv.my), d, 8);
			dv_text(r->st.dv.my_note, sizeof(r->st.dv.my_note), dl >= 12 ? d + 8 : d, dl >= 12 ? 4 : 0);
			r->st.dv.my_valid = true;
		} else if (strcmp(type, "DV TX Call") == 0 && dl >= 24) {
			dv_text(r->st.dv.ur, sizeof(r->st.dv.ur), d, 8);
			dv_text(r->st.dv.r1, sizeof(r->st.dv.r1), d + 8, 8);
			dv_text(r->st.dv.r2, sizeof(r->st.dv.r2), d + 16, 8);
			r->st.dv.tx_valid = true;
		} else if (strcmp(type, "DV TX Message") == 0) {
			dv_text(r->st.dv.msg, sizeof(r->st.dv.msg), d, dl < 20 ? dl : 20);
			r->st.dv.msg_valid = true;
		} else {
			return 0;
		}
		if (r->trace != NULL)
			fprintf(r->trace, "rig: DV MY \"%s\" /%s UR \"%s\" R1 \"%s\" R2 \"%s\" MSG \"%s\"\n", r->st.dv.my,
				r->st.dv.my_note, r->st.dv.ur, r->st.dv.r1, r->st.dv.r2, r->st.dv.msg);
		return RADIO_CHG_FLAGS;
	}

	case K_DV_RX: {
		// Addition 69 (2026-12-11): what is received in DV, read with 02 after 20 00-02 (01 is
		// the transceive output's), as Icom's CI-V reference (IC-7110) has it and the IC-9700
		// answers (traces 2026-12-11). The 02 comes back first. 20 00: two header flag bytes,
		// the caller (8), its note (4), the called station (8), R1 the access / area repeater
		// (8; on a gateway call its gateway), R2 the link / gateway repeater (8). 20 01: the
		// message (20), then the caller and its note again. 20 02: the status bits
		// (RADIO_DV_RX_*). FF in place of the data: nothing heard since the rig was switched on
		const char *type = r->def.cmds[cmd].type;

		if (r->dvrx_pending > 0)
			r->dvrx_pending--;
		if (dl >= 2 && (d[0] == 0x01 || d[0] == 0x02) && strcmp(type, "GPS Position") != 0) {	/* the 02 asked with */
			d++;
			dl--;
		}
		if (strcmp(type, "DV RX Status") == 0) {
			if (dl < 1)
				return 0;
			if (r->st.dv.rx_status.valid && r->st.dv.rx_status.value == d[0])
				return 0;
			r->st.dv.rx_status.valid = true;
			r->st.dv.rx_status.value = d[0];
			if ((d[0] & (RADIO_DV_RX_VOICE | RADIO_DV_RX_SIGNAL)) != 0)
				r->st.dv.rx_seen = true;	/* received while connected: its age is known */
			if (r->trace != NULL)
				fprintf(r->trace, "rig: DV RX status %02x%s%s%s%s%s%s%s\n", d[0],
					(d[0] & RADIO_DV_RX_VOICE) != 0 ? " voice" : "",
					(d[0] & RADIO_DV_RX_SIGNAL) != 0 ? " signal" : "",
					(d[0] & RADIO_DV_RX_LAST_MINE) != 0 ? " last-mine" : "",
					(d[0] & RADIO_DV_RX_BK) != 0 ? " BK" : "",
					(d[0] & RADIO_DV_RX_EMR) != 0 ? " EMR" : "",
					(d[0] & RADIO_DV_RX_OTHER) != 0 ? " not-DV" : "",
					(d[0] & RADIO_DV_RX_LOSS) != 0 ? " loss" : "");
			return RADIO_CHG_FLAGS;
		}
		if (strcmp(type, "DV RX Message") == 0) {
			char m[sizeof(r->st.dv.rx_msg)];
			const bool none = dl < 1 || d[0] == 0xff;

			if (none)
				m[0] = '\0';
			else
				dv_text(m, sizeof(m), d, dl < 20 ? dl : 20);
			if (r->st.dv.rx_msg_valid == !none && strcmp(m, r->st.dv.rx_msg) == 0)
				return 0;
			memcpy(r->st.dv.rx_msg, m, sizeof(m));
			r->st.dv.rx_msg_valid = !none;
			if (r->trace != NULL)
				fprintf(r->trace, "rig: DV RX message \"%s\"%s\n", m, none ? " (none)" : "");
			return RADIO_CHG_FLAGS;
		}
		if (strcmp(type, "GPS Position") == 0) {
			// Addition 71: the rig's own position (23 00); FF or no fix: none
			struct dv_position pos;
			const bool ok = dv_fix_parse(d, dl, &pos);

			if (!ok) {
				if (!r->st.dv.my_pos_valid)
					return 0;
				r->st.dv.my_pos_valid = false;
				return RADIO_CHG_FLAGS;
			}
			if (r->st.dv.my_pos_valid && r->st.dv.my_lat == pos.lat && r->st.dv.my_lon == pos.lon)
				return 0;
			r->st.dv.my_pos_valid = true;
			r->st.dv.my_lat = pos.lat;
			r->st.dv.my_lon = pos.lon;
			dv_locator(pos.lat, pos.lon, r->st.dv.my_locator);
			if (r->trace != NULL)
				fprintf(r->trace, "rig: GPS Position %.5f %.5f %s\n", pos.lat, pos.lon, r->st.dv.my_locator);
			return RADIO_CHG_FLAGS;
		}
		if (strcmp(type, "DV RX GPS") == 0) {
			// Addition 70: the D-PRS position, with or without the data number 00 first (the
			// position starts with the call in ASCII, never 00); FF: none heard
			struct dv_position pos;
			const size_t sk = dl >= 1 && d[0] == 0x00 ? 1 : 0;
			const bool ok = dl > sk && d[0] != 0xff && dv_position_parse(d + sk, dl - sk, &pos);

			if (!ok) {
				if (!r->st.dv.gps_valid)
					return 0;
				r->st.dv.gps_valid = false;
				return RADIO_CHG_FLAGS;
			}
			if (r->st.dv.gps_valid && strcmp(r->st.dv.gps_call, pos.call) == 0 && r->st.dv.gps_lat == pos.lat &&
					r->st.dv.gps_lon == pos.lon && strcmp(r->st.dv.gps_time, pos.time) == 0 &&
					r->st.dv.gps_course == pos.course && r->st.dv.gps_speed_tenths == pos.speed_tenths)
				return 0;
			r->st.dv.gps_valid = true;
			memcpy(r->st.dv.gps_call, pos.call, sizeof(r->st.dv.gps_call));
			memcpy(r->st.dv.gps_symbol, pos.symbol, sizeof(r->st.dv.gps_symbol));
			r->st.dv.gps_lat = pos.lat;
			r->st.dv.gps_lon = pos.lon;
			r->st.dv.gps_alt_valid = pos.alt_valid;
			r->st.dv.gps_alt_m = pos.alt_m;
			r->st.dv.gps_course = pos.course;
			r->st.dv.gps_speed_tenths = pos.speed_tenths;
			memcpy(r->st.dv.gps_time, pos.time, sizeof(r->st.dv.gps_time));
			dv_locator(pos.lat, pos.lon, r->st.dv.gps_locator);
			if (r->trace != NULL)
				fprintf(r->trace, "rig: DV RX GPS \"%s\" %.5f %.5f %s alt %s%.1f course %d speed %d time \"%s\"\n",
					pos.call, pos.lat, pos.lon, r->st.dv.gps_locator, pos.alt_valid ? "" : "-", pos.alt_m,
					pos.course, pos.speed_tenths, pos.time);
			return RADIO_CHG_FLAGS;
		}
		if (strcmp(type, "DV RX GPS Message") == 0) {
			// Addition 70: call / SSID (9), then the message (up to 43); FF: none heard
			char call[sizeof(r->st.dv.gps_msg_call)];
			char m[sizeof(r->st.dv.gps_msg)];
			const bool none = dl < 9 || d[0] == 0xff;
			size_t k;

			call[0] = '\0';
			m[0] = '\0';
			if (!none) {
				dv_text(call, sizeof(call), d, 9);
				for (k = strlen(call); k > 0 && call[k - 1] == ' '; k--)
					call[k - 1] = '\0';
				// The message up to an FF (none: the IC-9700 sends the call and FF, trace 2026-12-12)
				size_t ml = dl - 9 < 43 ? dl - 9 : 43;
				const uint8_t *ff = memchr(d + 9, 0xff, ml);

				if (ff != NULL)
					ml = (size_t)(ff - (d + 9));
				dv_text(m, sizeof(m), d + 9, ml);
				for (k = strlen(m); k > 0 && m[k - 1] == ' '; k--)
					m[k - 1] = '\0';
			}
			if (r->st.dv.gps_msg_valid == !none && strcmp(call, r->st.dv.gps_msg_call) == 0 && strcmp(m, r->st.dv.gps_msg) == 0)
				return 0;
			r->st.dv.gps_msg_valid = !none;
			memcpy(r->st.dv.gps_msg_call, call, sizeof(call));
			memcpy(r->st.dv.gps_msg, m, sizeof(m));
			if (r->trace != NULL)
				fprintf(r->trace, "rig: DV RX GPS message \"%s\" \"%s\"%s\n", call, m, none ? " (none)" : "");
			return RADIO_CHG_FLAGS;
		}
		if (strcmp(type, "DV RX Call") == 0) {
			char call[sizeof(r->st.dv.rx_call)];
			const size_t keep = dl < sizeof(r->st.dv.rx_raw) ? dl : sizeof(r->st.dv.rx_raw);
			const bool same_raw = r->st.dv.rx_raw_len == keep && memcmp(r->st.dv.rx_raw, d, keep) == 0;

			r->st.dv.rx_raw_len = (uint8_t)keep;
			memcpy(r->st.dv.rx_raw, d, keep);
			if (dl < 1 || d[0] == 0xff) {	/* nothing heard since power on */
				if (!r->st.dv.rx_valid)
					return 0;
				r->st.dv.rx_valid = false;
				r->st.dv.rx_flags = -1;
				return RADIO_CHG_FLAGS;
			}
			r->st.dv.rx_flags = -1;
			if (dl >= 38) {			/* the two header flag bytes */
				r->st.dv.rx_flags = (d[0] << 8) | d[1];
				d += 2;
				dl -= 2;
			}
			if (dl < 8)
				return 0;
			dv_text(call, sizeof(call), d, 8);
			dv_text(r->st.dv.rx_note, sizeof(r->st.dv.rx_note), dl >= 12 ? d + 8 : d, dl >= 12 ? 4 : 0);
			dv_text(r->st.dv.rx_ur, sizeof(r->st.dv.rx_ur), dl >= 20 ? d + 12 : d, dl >= 20 ? 8 : 0);
			dv_text(r->st.dv.rx_r1, sizeof(r->st.dv.rx_r1), dl >= 28 ? d + 20 : d, dl >= 28 ? 8 : 0);
			dv_text(r->st.dv.rx_r2, sizeof(r->st.dv.rx_r2), dl >= 36 ? d + 28 : d, dl >= 36 ? 8 : 0);
			if (call[0] != '\0' && strspn(call, " ") != strlen(call)) {
				if (!r->st.dv.rx_valid || strcmp(call, r->st.dv.rx_call) != 0) {
					if (r->st.dv.rx_seq++ != 0)
						r->st.dv.rx_seen = true;	/* a new caller after the first read */
				}
				r->st.dv.rx_heard_ms = now_ms;
			}
			memcpy(r->st.dv.rx_call, call, sizeof(call));
			r->st.dv.rx_valid = true;
			if (same_raw)
				return 0;
			if (r->trace != NULL) {
				fprintf(r->trace, "rig: DV RX call \"%s\" /%s UR \"%s\" R1 \"%s\" R2 \"%s\" flags %04x raw", r->st.dv.rx_call,
					r->st.dv.rx_note, r->st.dv.rx_ur, r->st.dv.rx_r1, r->st.dv.rx_r2, (unsigned int)r->st.dv.rx_flags);
				for (size_t k = 0; k < r->st.dv.rx_raw_len; k++)
					fprintf(r->trace, " %02x", r->st.dv.rx_raw[k]);
				fprintf(r->trace, "\n");
			}
			return RADIO_CHG_FLAGS;
		}
		return 0;
	}

	case K_BAND_STACK: {
		// Addition 39: 1A 01 band register freq(5) mode filter, then (most rigs) the data
		// mode in the high nibble of the next byte with the tone type in the low one, and
		// the tone settings after it (not used)
		struct radio_band_stack one;
		struct radio_band_stack *b = &one;

		if (dl < 9)
			return 0;
		// Addition 49: the quiet SUB read's answer is SUB's frequency and mode, not a
		// band key's register (that stays as it was)
		if (r->xchg_step == 6 && bcd1(d[0]) == r->xchg_quiet_bsr && bcd1(d[1]) == 1) {
			const uint64_t hz = bcd_freq(d + 2, 5);

			r->xchg_due = true;
			if (hz == 0)
				return 0;
			// Addition 51: SUB on MAIN's band cannot be (the rig refuses it): a stale
			// answer (SDR9700 refreshes on the same check). SUB taken as not known, so
			// the next read selects it once and reads it as it is
			if (r->st.rx[0].freq_valid[0] && band_index(r, hz) == band_index(r, r->st.rx[0].freq_hz[0])) {
				r->st.rx[1].freq_valid[0] = false;
				return 0;
			}
			r->st.rx[1].freq_hz[0] = hz;
			r->st.rx[1].freq_valid[0] = true;
			{
				struct radio_band_stack q;	/* addition 61: the data byte where the MemFormat has it */

				memset(&q, 0, sizeof(q));
				q.data = dl >= 10 ? (d[9] >> 4) & 0x0f : 0;
				bsr_tone_dup(r, d, dl, &q);
				set_mode(r, &r->st.rx[1].mode[0], bcd1(d[7]), q.data, d[8]);
			}
			return RADIO_CHG_FREQ;
		}
		memset(b, 0, sizeof(*b));
		b->bsr = bcd1(d[0]);
		b->reg = bcd1(d[1]);
		b->freq_hz = bcd_freq(d + 2, 5);
		b->mode_reg = bcd1(d[7]);
		b->filter = d[8];
		b->data = dl >= 10 ? (d[9] >> 4) & 0x0f : 0;
		bsr_tone_dup(r, d, dl, b);	/* addition 61: by the MemFormat (the IC-9700's data too) */
		b->mode_num = -1;
		for (size_t m = 0; m < r->def.n_modes; m++) {
			if (r->def.modes[m].reg == b->mode_reg) {
				b->mode_num = r->def.modes[m].num;
				break;
			}
		}
		b->valid = b->freq_hz != 0;
		// Addition 57 (2026-12-08): each register (1-3) kept apart for the register list; the
		// band key's answer (bstack) is register 1 only, so a list read never stands in for it
		if (b->reg >= 1 && b->reg <= 3) {
			r->bstack_reg[b->reg - 1] = *b;
			r->bstack_reg_seq++;
		}
		if (b->reg == 1) {
			r->bstack = *b;
			r->bstack_seq++;
		}
		return RADIO_CHG_FLAGS;
	}

	case K_SCOPE_WAVE: {
		struct radio_scope_row *row;

		if (dl < 1 || r->def.spect_seq_max == 0)
			return 0;
		receiver = d[0];
		if (receiver >= RADIO_MAX_RX)
			return 0;
		row = &r->row[receiver];
		r->scope[receiver].keyed = r->st.transmit.valid && r->st.transmit.value != 0;	/* addition 90 */
		if (scope_asm_parse(&r->scope[receiver], d + 1, dl - 1, r->st.model_id,
					(size_t)r->def.spect_len_max, row)) {
			row->seq = ++r->row_seq;
			row->time_ms = now_ms;
			r->st.scope_rows++;

			// The first scope row: the recurring Scope On/Off goes, as wfview does
			// (receiverwidget: queue->del(funcScopeOnOff, 0) once scope data came).
			// Sent on, it put the rig back on its scope screen several times a
			// second: menus closed, the focus taken (IC-7851, IC-9700, IC-7760)
			if (!r->scope_seen) {
				r->scope_seen = true;
				queue_del(r, rig_cmd_index(r, "Scope On/Off"), 0);
			}

			return RADIO_CHG_SCOPE;
		}
		return 0;
	}

	case K_SCOPE_MODE:
		if (dl < 2 || d[0] >= RADIO_MAX_RX)
			return 0;
		r->st.rx[d[0]].scope.mode.valid = true;
		r->st.rx[d[0]].scope.mode.value = d[1];
		return RADIO_CHG_SCOPE_CFG;

	case K_SCOPE_SPAN: {
		uint64_t hz;

		if (dl < 2 || d[0] >= RADIO_MAX_RX)
			return 0;
		receiver = d[0];
		hz = parse_frequency(d + 1, dl - 1, 3);
		for (i = 0; i < r->def.n_spans; i++) {
			if (r->def.spans[i].freq == hz) {
				r->st.rx[receiver].scope.span_hz.valid = true;
				r->st.rx[receiver].scope.span_hz.value = (int)hz;
			}
		}
		return RADIO_CHG_SCOPE_CFG;
	}

	case K_SCOPE_EDGE:
		if (dl < 2 || d[0] >= RADIO_MAX_RX)
			return 0;
		r->st.rx[d[0]].scope.edge.valid = true;
		r->st.rx[d[0]].scope.edge.value = bcd1(d[1]);
		return RADIO_CHG_SCOPE_CFG;

	case K_SCOPE_HOLD:
		if (dl < 2 || d[0] >= RADIO_MAX_RX)
			return 0;
		r->st.rx[d[0]].scope.hold.valid = true;
		r->st.rx[d[0]].scope.hold.value = d[1] != 0;
		return RADIO_CHG_SCOPE_CFG;

	case K_SCOPE_REF: {
		int ref;

		if (dl < 4 || d[0] >= RADIO_MAX_RX)
			return 0;
		ref = bcd_uint(d[1], d[2]) / 10;
		if (d[3] != 0)
			ref *= -1 * d[3];
		r->st.rx[d[0]].scope.ref.valid = true;
		r->st.rx[d[0]].scope.ref.value = ref;
		return RADIO_CHG_SCOPE_CFG;
	}

	case K_SCOPE_SPEED:
		if (dl < 2 || d[0] >= RADIO_MAX_RX)
			return 0;
		r->st.rx[d[0]].scope.speed.valid = true;
		r->st.rx[d[0]].scope.speed.value = d[1];
		return RADIO_CHG_SCOPE_CFG;

	case K_SCOPE_RX_OTHER: {
		// Addition 10 (2026-11-28): VBW, RBW and Center Type kept per receiver
		struct radio_value *v;

		if (dl < 2)
			return 0;
		v = scope_other(r, cmd, d[0]);
		if (v == NULL)
			return 0;
		v->valid = true;
		v->value = bcd1(d[1]);
		return RADIO_CHG_SCOPE_CFG;
	}

	case K_ACTION:
	case K_FREQ_OFFSET_SET:	/* addition 55: set only, read with 0C */
	case K_SET_BCD1:
	case K_SEND_CW:
	case K_TRANSCEIVER_ID:
	case K_NONE:
	case K_IGNORE:
		break;
	}

	return 0;
}

//
// Addition 27 (2026-11-29, not in wfview): the band exchange. A two-receiver rig without
// Command29 (IC-9700) answers frequency and mode for the selected band only; wfview
// shows that one. Every C_XCHG_MS, with nothing queued and not in TX, the other band
// is selected a moment and read: select (ack), frequency, mode, select back (ack). Each
// step waits for the rig's answer (C_XCHG_STEP_MS at most) and the queue waits for the
// whole exchange, so a reply is never taken for the wrong band and a PTT goes out on
// the band the user selected. Unasked frequency / mode frames in between are dropped
//

#define C_XCHG_MS	3000
#define C_XCHG_STEP_MS	300
#define C_XCHG_QUIET_MS	1000	/* addition 49: the quiet SUB read, nothing to see on the rig */
#define C_XCHG_CHECKS	3	/* band checks before the exchange is given up (addition 32) */

static void xchg_send(struct rig *r, int cmd)
{
	struct rig_item it;

	memset(&it, 0, sizeof(it));
	it.cmd = cmd;
	send_item(r, &it);
}

static bool sub_is_selected(const struct rig *r)
{
	return r->st.rx_selected.valid && r->st.rx_selected.value == 1;
}

enum xchg_why {
	XCHG_OK,		/* the ack or the reply */
	XCHG_NG,		/* the rig refused */
	XCHG_TIMEOUT
};

// The next step after an answer or a time-out
static void xchg_advance(struct rig *r, int64_t now_ms, enum xchg_why why)
{
	switch (r->xchg_step) {
	case 1:
		if (why == XCHG_NG) {
			// NG: the rig did not change bands, nothing to undo
			r->xchg_step = 0;
			r->xchg_next_ms = now_ms + r->xchg_ms;
			return;
		}
		if (why == XCHG_TIMEOUT) {
			// No answer: it may have changed bands, select back
			r->xchg_step = 4;
			xchg_send(r, r->xchg_sel[sub_is_selected(r) ? 1 : 0]);
			break;
		}
		// Addition 32: did the rig change bands? (an IC-9700 acked SUB select and stayed
		// on MAIN: its MAIN frequency was read into SUB, and every exchange selected
		// MAIN again, so a SUB selected meanwhile went back, 2026-11-29)
		r->xchg_step = 5;
		r->xchg_tries = 1;
		r->xchg_seen = -1;
		xchg_send(r, r->xchg_band);
		break;
	case 5:
		if (why == XCHG_OK && r->xchg_seen == r->xchg_target) {
			r->xchg_step = 2;
			xchg_send(r, r->xchg_freq);
			break;
		}
		if (r->xchg_tries < C_XCHG_CHECKS) {
			r->xchg_tries++;
			r->xchg_seen = -1;
			xchg_send(r, r->xchg_band);
			break;
		}
		// It stayed: no more exchanges on this connection; the other band selected
		// back all the same in case it changed late
		r->xchg_broken = true;
		r->xchg_step = 4;
		xchg_send(r, r->xchg_sel[sub_is_selected(r) ? 1 : 0]);
		break;
	case 2:
		r->xchg_step = 3;
		xchg_send(r, r->xchg_mode);
		break;
	case 6:
		// Addition 49: the quiet SUB read answered, refused or timed out: no band to
		// select back
		r->xchg_step = 0;
		r->xchg_next_ms = now_ms + C_XCHG_QUIET_MS;
		return;
	case 3:
		if (r->xchg_direct) {	/* addition 35: SUB was selected, nothing to select back */
			r->xchg_step = 0;
			r->xchg_next_ms = now_ms + r->xchg_ms;
			return;
		}
		r->xchg_step = 4;
		xchg_send(r, r->xchg_sel[sub_is_selected(r) ? 1 : 0]);
		break;
	default:
		r->xchg_step = 0;
		r->xchg_next_ms = now_ms + r->xchg_ms;
		return;
	}
	r->xchg_deadline_ms = now_ms + C_XCHG_STEP_MS;
}

// From rig_tick: true while the exchange holds the line (the queue waits)
static bool xchg_tick(struct rig *r, int64_t now_ms)
{
	if (r->xchg_step != 0) {
		if (now_ms >= r->xchg_deadline_ms)
			xchg_advance(r, now_ms, XCHG_TIMEOUT);
		return r->xchg_step != 0;
	}
	if (!r->xchg_capable || !r->st.rx_selected.valid || now_ms < r->xchg_next_ms)
		return false;
	if (r->st.sub_off)
		return false;	/* addition 45: dual watch off, MAIN alone: no SUB to read */
	if (r->q[RIG_PRIO_IMMEDIATE].n != 0)
		return false;
	r->xchg_target = 1;	/* addition 35: SUB is read; MAIN comes with 25 / 26 */
	r->xchg_deadline_ms = now_ms + C_XCHG_STEP_MS;

	// SUB selected: read as it is, no band change (so also with the exchange off)
	if (sub_is_selected(r)) {
		r->xchg_direct = true;
		r->xchg_step = 2;
		xchg_send(r, r->xchg_freq);
		return true;
	}
	// Addition 49 (2026-12-03): MAIN selected and SUB's band known: SUB read from that
	// band's stacking register (1A 01 band 01, which holds SUB's frequency and mode as they
	// are, an IC-9700 trace), no band selected for it. Selecting SUB for the read lit the
	// lower band a moment every 3 s on the rig (seen as the display "dance")
	// Polled, not left to the rig's broadcasts (a CI-V study of firmware E1.50, 2026-12-09):
	// the IC-9700 broadcasts (00 / 01) a frequency or mode change on the selected band only,
	// and never to the port that made it; SUB tuned on the front panel while MAIN is
	// selected sends nothing, so this read is the only way it shows. Keep it
	if (r->xchg_on && r->xchg_bstack >= 0 && r->st.rx[1].freq_valid[0]) {
		const int b = band_index(r, r->st.rx[1].freq_hz[0]);
		const int bsr = b >= 0 ? r->def.bands[b].bsr : 0;

		if (bsr > 0 && bsr <= 99) {
			struct rig_item it;

			memset(&it, 0, sizeof(it));
			it.cmd = r->xchg_bstack;
			it.arg = true;
			it.val[0] = bcd_encode_char(bsr);
			it.val[1] = 0x01;
			it.vlen = 2;
			r->xchg_direct = false;
			r->xchg_quiet_bsr = bsr;
			r->xchg_step = 6;
			send_item(r, &it);
			return true;
		}
	}
	if (!r->xchg_on || r->xchg_broken || (r->st.transmit.valid && r->st.transmit.value != 0))
		return false;
	r->xchg_direct = false;
	r->xchg_step = 1;
	xchg_send(r, r->xchg_sel[1]);
	return true;
}

// At the rig file: can this rig do it
static void xchg_setup(struct rig *r)
{
	// Addition 35: the other band read with Freq Get / Mode Get (03 / 04, the selected
	// band's); 25 / 26 are MAIN's on an IC-9700 whichever band is selected (a trace:
	// SUB selected, 25 00 gave the MAIN frequency)
	const int f_get = rig_cmd_index(r, "Freq Get");
	const int m_get = rig_cmd_index(r, "Mode Get");

	r->xchg_step = 0;
	r->xchg_due = false;
	r->xchg_next_ms = 0;
	r->xchg_sel[0] = rig_cmd_index(r, "VFO Main Select");
	r->xchg_sel[1] = rig_cmd_index(r, "VFO Sub Select");
	r->xchg_freq = f_get >= 0 ? f_get : rig_cmd_index(r, "Selected Freq");
	r->xchg_mode = m_get >= 0 ? m_get : rig_cmd_index(r, "Selected Mode");
	r->xchg_direct = false;
	r->xchg_band = rig_cmd_index(r, "VFO Main/Sub Band");
	// Addition 49: SUB read from its band stacking register, without selecting it: seen on
	// the IC-9700 only (register 01 holds SUB as it is there). Not on the IC-7110 (2026-12-18:
	// unknown whether its register does; the fakerig gave the stored one, SUB stood still):
	// SUB selected for the read there, as before addition 49
	r->xchg_bstack = strcmp(r->def.model, "IC-9700") == 0 ? rig_cmd_index(r, "Band Stacking Reg") : -1;
	// IC-7110: each SUB read (07 D1, read, 07 D0) gave a burst of scope data and an audio
	// dropout on its Wi-Fi, every 3 s; every 15 s still shows a SUB change made on the rig
	// (2026-12-19)
	r->xchg_ms = strcmp(r->def.model, "IC-7110") == 0 ? 15000 : C_XCHG_MS;
	r->xchg_quiet_bsr = 0;
	r->xchg_broken = false;
	r->xchg_capable = r->st.receivers > 1 && !r->def.has_command29 && r->xchg_sel[0] >= 0 &&
		r->xchg_sel[1] >= 0 && rig_cmd_index(r, "VFO Main/Sub Band") >= 0 && r->xchg_freq >= 0 &&
		r->xchg_mode >= 0;
	if (r->xchg_capable)
		r->st.rx_absolute = true;	/* addition 35: rx[0] MAIN (25 / 26), rx[1] SUB */
}

void rig_set_band_exchange(struct rig *r, bool on)
{
	r->xchg_on = on;
}

bool rig_band_exchange_active(const struct rig *r)
{
	return r->xchg_on && r->xchg_capable;
}

//
// parseData: split on FD, check FE FE and the "to" address
//

static uint32_t parse_frame(struct rig *r, const uint8_t *f, size_t len, int64_t now_ms)
{
	// f includes FE FE .. FD
	if (len < 5 || f[0] != 0xfe || f[1] != 0xfe)	/* FE FE to from .. FD: 5 at least (4 wrapped len - 5 below; security review 2026-12-21) */
		return 0;

	switch (f[2]) {
	case 0xe0:
	case RIG_CONTROLLER_ADDR:
		break;
	case 0x00:
		// Our own broadcast echoed back: from E1 to 00
		if (f[3] == RIG_CONTROLLER_ADDR)
			return 0;
		break;
	default:
		return 0;
	}

	// Payload must not contain FE
	if (memchr(f + 4, 0xfe, len - 5) != NULL)
		return 0;

	return parse_command(r, f + 4, len - 5, f[3], now_ms);
}

void rig_input(struct rig *r, const uint8_t *civ, size_t len, int64_t now_ms)
{
	uint32_t groups = 0;
	size_t i;

	if (r->failed)
		return;
	trace_frame(r, '<', civ, len);

	for (i = 0; i < len; i++) {
		if (r->in_len < sizeof(r->in))
			r->in[r->in_len++] = civ[i];
		else
			r->in_len = 0;

		if (civ[i] == 0xfd) {
			size_t start = 0;

			// A frame starts at the last FE FE pair before FD
			while (start + 1 < r->in_len && !(r->in[start] == 0xfe && r->in[start + 1] == 0xfe))
				start++;
			if (start + 1 < r->in_len)
				groups |= parse_frame(r, r->in + start, r->in_len - start, now_ms);
			if (r->xchg_due) {
				r->xchg_due = false;
				xchg_advance(r, now_ms, r->xchg_ng && r->xchg_step == 1 ? XCHG_NG : XCHG_OK);
				r->xchg_ng = false;
			}
			r->in_len = 0;
			if (r->failed)
				return;
		}
	}

	groups |= r->chg_extra;	/* addition 59 */
	r->chg_extra = 0;
	if (groups != 0 && r->ev.changed != NULL)
		r->ev.changed(r->ev.ctx, groups);
}

//
// Start: query the Transceiver ID by broadcast until the rig answers
//

void rig_init(struct rig *r, const char *rig_dir, uint32_t baudrate, int poll_ms,
		const struct rig_events *ev, int64_t now_ms)
{
	struct rig_item it;
	size_t i;

	memset(r, 0, sizeof(*r));
	snprintf(r->rig_dir, sizeof(r->rig_dir), "%s", rig_dir);
	r->baudrate = baudrate;
	r->poll_ms_user = poll_ms;
	r->ev = *ev;
	r->civ_addr = 0x00;
	r->counter = RIG_PRIO_IMMEDIATE;
	r->xchg_on = true;	/* addition 27 */
	r->scope_want = true;	/* addition 94 */
	r->mem_group_user = -1;	/* addition 60: the group follows the band until one is picked */
	for (i = 0; i < 6; i++)
		r->dvrx_cmd[i] = -1;	/* additions 69, 70: none before the rig file */
	for (i = 0; i < RADIO_MAX_RX; i++)
		scope_asm_reset(&r->scope[i]);
	set_interval(r);
	r->t_next = now_ms + r->interval_ms;

	it.cmd = RIG_CMD_ID;
	it.receiver = 0;
	it.recurring = true;
	it.has_value = false;
	it.value = 0;
	it.range_check = false;
	it.arg = false;
	it.vlen = 0;
	rig_queue_add(r, RIG_PRIO_HIGH, &it, true);
}

//
// Scheduler: one item per interval (cachingQueue::run)
//

//
// Addition 69 (2026-12-11, not in wfview): what is received in DV. The rig sends none of it
// on its own over the LAN (traced 2026-12-10), so while a receiver is in DV it is read: the
// status, the call signs, the status again, the message, then (addition 70) status, the
// GPS position, status, the GPS message, one each 250 ms (status 2 a second, call and
// message 1, GPS one each 2 s). Never outside DV: there the rig may refuse them (FA)
//

static bool dvrx_in_dv(const struct rig *r)
{
	for (int i = 0; i < r->st.receivers && i < RADIO_MAX_RX; i++) {
		if (r->st.rx[i].mode[0].valid && strcmp(r->st.rx[i].mode[0].name, "DV") == 0)
			return true;
	}
	return false;
}

static bool dvrx_tick(struct rig *r, int64_t now_ms)
{
	// status, call, status, message, status, GPS position, status, GPS message (addition 70)
	static const int C_ROUND[] = { 0, 1, 0, 2, 0, 3, 0, 4 };
	struct rig_item it;
	int cmd;

	if (r->dvrx_cmd[0] < 0 && r->dvrx_cmd[1] < 0 && r->dvrx_cmd[2] < 0 && r->dvrx_cmd[3] < 0)
		return false;
	if (!dvrx_in_dv(r) || r->q[RIG_PRIO_IMMEDIATE].n != 0 || now_ms < r->dvrx_next_ms)
		return false;
	if (r->dvrx_pending > 4)
		r->dvrx_pending = 0;	/* unanswered: start again */
	// Addition 71: the own position each 10 s, as a read with no argument (an FA to it is
	// the DV round's, no refusal)
	cmd = r->dvrx_cmd[5];
	if (cmd >= 0 && r->def.cmds[cmd].get && now_ms >= r->dvrx_my_next_ms) {
		r->dvrx_my_next_ms = now_ms + 10000;
		r->dvrx_next_ms = now_ms + 250;
		memset(&it, 0, sizeof(it));
		it.cmd = cmd;
		it.arg = true;
		it.vlen = 0;
		r->dvrx_pending++;
		send_item(r, &it);
		return true;
	}
	cmd = r->dvrx_cmd[C_ROUND[r->dvrx_step % 8]];
	r->dvrx_step = (r->dvrx_step + 1) % 8;
	r->dvrx_next_ms = now_ms + 250;
	if (cmd < 0 || !r->def.cmds[cmd].get)
		return false;
	memset(&it, 0, sizeof(it));
	it.cmd = cmd;
	it.arg = true;
	it.val[0] = 0x02;	/* read: 02 (01 writes; the IC-9700 refused 01 reads, trace 2026-12-11) */
	it.vlen = 1;
	// DV RX GPS (20 03) as 20 04: 02 alone. The IC-9700 refused 02 00 (FA, the data number
	// 00 asked with; trace 2026-12-16), which only fakerig took
	r->dvrx_pending++;
	send_item(r, &it);
	return true;
}

void rig_tick(struct rig *r, int64_t now_ms)
{
	enum rig_prio prio = RIG_PRIO_IMMEDIATE;
	struct rig_queue_slot *s;
	struct rig_item it;

	if (r->failed || now_ms < r->t_next)
		return;
	r->t_next = now_ms + r->interval_ms;

	// Addition 27: the band exchange holds the line while it runs
	if (xchg_tick(r, now_ms))
		return;
	// Addition 69: the DV receive reads, in DV only
	if (dvrx_tick(r, now_ms))
		return;

	if (r->q[RIG_PRIO_IMMEDIATE].n == 0) {
		const unsigned int c = r->counter;
		const bool tx = r->st.transmit.valid && r->st.transmit.value != 0;

		// Addition 73 (2026-12-12, not in wfview): of the 22 ticks a round Highest (the S
		// meters) had every even one, Medium High, Medium and Medium Low one each. A
		// receiver key changed on the rig (IC-785x: ANT, ATT, P.AMP, AGC, NB, NR at Medium
		// Low, some twenty reads) showed about 11 s later. While receiving, five even
		// ticks go to them: Medium Low and Medium three a round, Medium High two; the S
		// meters keep six (each of two read about every 180 ms). While transmitting the
		// TX meters keep all of Highest's
		// Addition 82 (2026-12-20): two of Highest's even ticks to the squelch status while
		// receiving (an RX lamp green on an open squelch): the S meters keep four (each of two
		// read about every 300 ms), the squelch of each of two about every 600 ms (one: 300)
		if (!tx && (c == 10 || c == 22) && r->q[RIG_PRIO_SQUELCH].n > 0)
			prio = RIG_PRIO_SQUELCH;
		else if (!tx && (c == 4 || c == 8 || c == 12 || c == 16 || c == 20))
			prio = c == 4 ? RIG_PRIO_MEDIUM_HIGH : (c == 8 || c == 16) ? RIG_PRIO_MEDIUM_LOW : RIG_PRIO_MEDIUM;
		else if (c % RIG_PRIO_HIGHEST == 0)
			prio = RIG_PRIO_HIGHEST;
		else if (c % RIG_PRIO_HIGH == 0)
			prio = RIG_PRIO_HIGH;
		else if (c % RIG_PRIO_MEDIUM_HIGH == 0)
			prio = RIG_PRIO_MEDIUM_HIGH;
		else if (c % RIG_PRIO_MEDIUM == 0)
			prio = RIG_PRIO_MEDIUM;
		else if (c % RIG_PRIO_MEDIUM_LOW == 0)
			prio = RIG_PRIO_MEDIUM_LOW;
		else if (c % RIG_PRIO_LOW == 0)
			prio = RIG_PRIO_LOW;
		else if (c % RIG_PRIO_LOWEST == 0) {
			prio = RIG_PRIO_LOWEST;
			r->counter = RIG_PRIO_IMMEDIATE;
		}
	}
	r->counter++;

	s = &r->q[prio];
	if (s->n == 0) {
		// Addition 25 (2026-11-28, not in wfview): an idle tick reads the next value
		// no rig file polls (notch, APF, TPF, ... changed on the rig showed never)
		if (r->n_slow == 0)
			return;
		memset(&it, 0, sizeof(it));
		it.cmd = r->slow[r->slow_next].cmd;
		it.receiver = r->slow[r->slow_next].receiver;
		r->slow_next = (r->slow_next + 1) % r->n_slow;
		send_item(r, &it);
		return;
	}

	it = s->items[s->n - 1];
	s->n--;

	if (it.recurring && prio != RIG_PRIO_IMMEDIATE)
		slot_insert(s, &it, false);

	send_item(r, &it);
}

int64_t rig_next_deadline(const struct rig *r)
{
	return r->failed ? 0 : r->t_next;
}

//
// ---- Controls (phase 4) ----
//

//
// makeFreqPayload(freq, 5): BCD, least significant byte first
//

static uint8_t freq_payload(uint64_t hz, uint8_t *out)
{
	uint8_t n = hz >= 10000000000ull ? 6 : 5;
	uint8_t i;

	for (i = 0; i < n; i++) {
		uint8_t a = (uint8_t)(hz % 10);

		hz /= 10;
		a = (uint8_t)(a | (hz % 10) << 4);
		hz /= 10;
		out[i] = a;
	}

	return n;
}

//
// bcdEncodeInt(quint16): 0..9999 as two BCD bytes
//

static uint8_t bcd_encode_int(int v, uint8_t *out)
{
	if (v < 0 || v > 9999)
		return 0;
	out[0] = (uint8_t)((v / 100) % 10 | ((v / 1000) << 4));
	out[1] = (uint8_t)(v % 10 | ((v / 10) % 10) << 4);
	return 2;
}

//
// Queue a set at Immediate priority, unique (a newer set replaces a pending one)
//

static int queue_set_u(struct rig *r, int cmd, uint8_t receiver, const uint8_t *val, uint8_t vlen,
		bool range_check, int value, bool unique)
{
	struct rig_item it;

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	if (cmd < 0 || !r->def.cmds[cmd].set)
		return RIG_ERR_UNSUPPORTED;
	if (range_check && (value < r->def.cmds[cmd].min || value > r->def.cmds[cmd].max))
		return RIG_ERR_RANGE;

	it.cmd = cmd;
	it.receiver = receiver;
	it.recurring = false;
	it.has_value = true;
	it.value = value;
	it.range_check = range_check;
	it.arg = false;
	it.vlen = vlen;
	memcpy(it.val, val, vlen);
	rig_queue_add(r, RIG_PRIO_IMMEDIATE, &it, unique);
	return 0;
}

// A set; a newer one of the same command replaces one still waiting
static int queue_set(struct rig *r, int cmd, uint8_t receiver, const uint8_t *val, uint8_t vlen,
		bool range_check, int value)
{
	return queue_set_u(r, cmd, receiver, val, vlen, range_check, value, true);
}

//
// Frequency command for a VFO (getVfoCommand, non-command29 rigs)
//

static int freq_cmd(const struct rig *r, uint8_t vfo)
{
	int c = rig_cmd_index(r, vfo ? "Unselected Freq" : "Selected Freq");

	if (c < 0 && vfo == 0)
		c = rig_cmd_index(r, "Freq Set");
	return c;
}

static int mode_cmd(const struct rig *r, uint8_t vfo)
{
	int c = rig_cmd_index(r, vfo ? "Unselected Mode" : "Selected Mode");

	if (c < 0 && vfo == 0)
		c = rig_cmd_index(r, "Mode Set");
	return c;
}

//
// Set a VFO frequency. The model shows the new value at once (wfview
// setFrequencyA(f, false)); the read-back after the set corrects it.
//

int rig_set_freq(struct rig *r, uint8_t vfo, uint64_t hz)
{
	uint8_t val[8];
	const uint8_t n = freq_payload(hz, val);
	int rc;

	if (vfo > 1)
		return RIG_ERR_RANGE;

	rc = queue_set(r, freq_cmd(r, vfo), 0, val, n, false, 0);
	if (rc == 0) {
		r->st.rx[0].freq_hz[vfo] = hz;
		r->st.rx[0].freq_valid[vfo] = true;
		if (r->ev.changed != NULL)
			r->ev.changed(r->ev.ctx, RADIO_CHG_FREQ);
	}

	return rc;
}

//
// ReceiverController::roundFrequency with tuningFloorZeros (wfview default niceTS)
//

uint64_t rig_round_frequency(uint64_t freq, int steps, uint32_t step_hz)
{
	uint64_t delta;
	uint64_t rem;
	uint64_t floored;

	if (step_hz < 1)
		step_hz = 1;

	// Airband 8.333 kHz (2026-11-21): the grid is 25 kHz / 3, not multiples of 8333 Hz
	// (that drifted: 900.000 stepped to 908.297, and every third channel missed the 25 kHz
	// mark). Channel k = round(freq * 3 / 25000); step the index, back to Hz, rounded
	if (step_hz == 8333u) {
		int64_t k = (int64_t)((freq * 3u + 12500u) / 25000u) + steps;

		if (k < 0)
			k = 0;
		return ((uint64_t)k * 25000u + 1u) / 3u;
	}

	delta = (uint64_t)(steps < 0 ? -(int64_t)steps : steps) * step_hz;
	rem = freq % step_hz;
	floored = freq - rem;

	if (steps > 0)
		return floored + delta;

	if (steps < 0) {
		const uint64_t down = rem ? delta - step_hz : delta;

		return floored - (down < floored ? down : floored);
	}

	return floored;
}

//
// Relative tuning from the current frequency; refused when it is unknown or 0
//

int rig_tune(struct rig *r, uint8_t vfo, int steps, uint32_t step_hz)
{
	if (vfo > 1)
		return RIG_ERR_RANGE;
	if (!r->st.rx[0].freq_valid[vfo] || r->st.rx[0].freq_hz[vfo] == 0)
		return RIG_ERR_RANGE;

	return rig_set_freq(r, vfo, rig_round_frequency(r->st.rx[0].freq_hz[vfo], steps, step_hz));
}

//
// Addition 9 (2026-11-28, not in wfview): one receiver of a two-receiver rig set
// directly, for clients with a frequency per receiver (RS-BA1 style MAIN and SUB).
// rig_set_freq's vfo is VFO A / B of the selected receiver; the IC-785x, 7610 and
// 7760 rig files have no Unselected Freq, so the other receiver could not be set.
// RX Frequency (25) takes the receiver byte: 00 the selected, 01 the unselected
// receiver, as radio_state.rx[]. Without it the selected receiver falls back to
// rig_set_freq; the unselected one is then not supported
//

int rig_set_rx_freq(struct rig *r, uint8_t rx, uint64_t hz)
{
	const int cmd = rig_cmd_index(r, "RX Frequency");
	uint8_t val[8];
	uint8_t n;
	int rc;

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	if (rx >= RADIO_MAX_RX || rx >= (uint8_t)r->st.receivers)
		return RIG_ERR_RANGE;
	// Addition 35: the band exchange rig's SUB while it is selected, with Freq Set (05,
	// the selected band's); MAIN is 25 00 (rig_set_freq) whichever band is selected
	if (cmd < 0 && rx == 1 && r->xchg_capable && sub_is_selected(r)) {
		const int fs = rig_cmd_index(r, "Freq Set");

		if (fs < 0 || !r->def.cmds[fs].set)
			return RIG_ERR_UNSUPPORTED;
		n = freq_payload(hz, val);
		rc = queue_set(r, fs, 0, val, n, false, 0);
		if (rc == 0) {
			r->st.rx[1].freq_hz[0] = hz;
			r->st.rx[1].freq_valid[0] = true;
			if (r->ev.changed != NULL)
				r->ev.changed(r->ev.ctx, RADIO_CHG_FREQ);
		}
		return rc;
	}
	if (cmd < 0 || !r->def.cmds[cmd].set)
		return rx == 0 ? rig_set_freq(r, 0, hz) : RIG_ERR_UNSUPPORTED;

	n = freq_payload(hz, val);
	rc = queue_set(r, cmd, rx, val, n, false, 0);
	if (rc == 0) {
		r->st.rx[rx].freq_hz[0] = hz;
		r->st.rx[rx].freq_valid[0] = true;
		if (r->ev.changed != NULL)
			r->ev.changed(r->ev.ctx, RADIO_CHG_FREQ);
	}
	return rc;
}

int rig_tune_rx(struct rig *r, uint8_t rx, int steps, uint32_t step_hz)
{
	if (rx >= RADIO_MAX_RX)
		return RIG_ERR_RANGE;
	if (!r->st.rx[rx].freq_valid[0] || r->st.rx[rx].freq_hz[0] == 0)
		return RIG_ERR_RANGE;

	return rig_set_rx_freq(r, rx, rig_round_frequency(r->st.rx[rx].freq_hz[0], steps, step_hz));
}

//
// Set mode by rig file mode number; data and filter as wfview modeInfo:
// bcd(reg) [data for Selected/Unselected Mode] [filter if the rig has filters]
//

// The command that puts the rig in VFO mode (07): VFO Mode (addition 67) or wfview's VFO
// Mode Select, settable; -1 none
static int vfo_mode_cmd(const struct rig *r)
{
	int c = rig_cmd_index(r, "VFO Mode");

	if (c < 0 || !r->def.cmds[c].set)
		c = rig_cmd_index(r, "VFO Mode Select");
	return c >= 0 && r->def.cmds[c].set ? c : -1;
}

int rig_set_mode(struct rig *r, uint8_t vfo, int mode_num, int data, int filter)
{
	uint8_t val[3];
	uint8_t n = 0;
	int reg = -1;
	bool wfm = false;
	int cmd;
	size_t i;

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	if (vfo > 1)
		return RIG_ERR_RANGE;

	for (i = 0; i < r->def.n_modes; i++) {
		if (r->def.modes[i].num == mode_num) {
			reg = r->def.modes[i].reg;
			wfm = strcmp(r->def.modes[i].name, "WFM") == 0;
		}
	}
	if (reg < 0)
		return RIG_ERR_RANGE;

	cmd = mode_cmd(r, vfo);

	// Addition 95 (2026-12-26): MAIN of the same rigs through RX Mode too (26 00 mode data
	// filter): Mode Set (06) has no data mode, so USB-D could not be set, and it goes to the
	// selected receiver, which may be SUB. On the IC-7600 only where the data mode matters
	if (vfo == 0 && cmd >= 0 && r->kind[cmd] != K_MODE) {
		const int rm = rig_cmd_index(r, "RX Mode");

		if (rm >= 0 && r->def.cmds[rm].set && (r->st.rx_absolute || data != 0 || r->st.rx[0].mode[0].data != 0)) {
			val[n++] = bcd_encode_char(reg);
			val[n++] = (uint8_t)data;
			if (r->def.n_filters > 0 && !wfm)
				val[n++] = (uint8_t)filter;
			return queue_set(r, rm, 0, val, n, false, 0);
		}
	}

	// Addition 15 (2026-11-28): the unselected receiver of a rig whose file has no
	// Unselected Mode (IC-7610, 7760, 785x: RX Mode only) through RX Mode with the
	// receiver byte (26 01 mode data filter), as addition 9 sets its frequency. Its
	// mode could not be set at all: the set was refused on the network thread
	if (cmd < 0 && vfo == 1) {
		cmd = rig_cmd_index(r, "RX Mode");
		if (cmd < 0)
			return RIG_ERR_UNSUPPORTED;
		val[n++] = bcd_encode_char(reg);
		val[n++] = (uint8_t)data;
		if (r->def.n_filters > 0 && !wfm)
			val[n++] = (uint8_t)filter;
		return queue_set(r, cmd, 1, val, n, false, 0);
	}

	val[n++] = bcd_encode_char(reg);
	if (cmd >= 0 && (r->kind[cmd] == K_MODE || r->kind[cmd] == K_MODE_UNSEL))
		val[n++] = (uint8_t)data;
	if (r->def.n_filters > 0 && !wfm)
		val[n++] = (uint8_t)filter;

	// Addition 67 (2026-12-10): out of DV to another mode, the rig's VFO mode first (07), as
	// the rig's own CALL/DR key: an IC-9700 in DR stayed in DR (M-CH) with the new mode on
	// the repeater's frequency. The rig goes to its VFO (frequency, duplex, tone of its own)
	// and the mode is set there. Only where the rig file has VFO Mode (IC-9700 / 705 / 905)
	if (vfo == 0) {
		const struct radio_mode *cur = &r->st.rx[r->st.rx_absolute && sub_is_selected(r) ? 1 : 0].mode[0];
		const int vm = vfo_mode_cmd(r);
		static const uint8_t C_NONE = 0;
		bool to_dv = false;

		for (i = 0; i < r->def.n_modes; i++)
			if (r->def.modes[i].num == mode_num && strcmp(r->def.modes[i].name, "DV") == 0)
				to_dv = true;
		if (vm >= 0 && r->def.cmds[vm].set && cur->valid && strcmp(cur->name, "DV") == 0 && !to_dv) {
			const int rc = queue_set_u(r, vm, 0, &C_NONE, 0, false, 0, false);

			if (rc != 0)
				return rc;
		}
	}
	return queue_set(r, cmd, 0, val, n, false, 0);
}

//
// Attenuator / preamp values must be one of the rig file entries (Num)
//

static bool value_listed(const struct rig *r, const char *type, int value)
{
	const struct rig_named *list = NULL;
	size_t n = 0;
	size_t i;

	if (strcmp(type, "Attenuator Status") == 0) {
		list = r->def.attenuators;
		n = r->def.n_attenuators;
	} else if (strcmp(type, "Preamp Status") == 0) {
		list = r->def.preamps;
		n = r->def.n_preamps;
	}

	if (list == NULL || n == 0)
		return true;
	for (i = 0; i < n; i++) {
		if (list[i].num == value)
			return true;
	}
	return false;
}

//
// Generic set by rig file command name, encoded per kind
//

static const uint8_t C_NO_DATA = 0;	/* a command without a value (memory actions, band select) */

int rig_set_value(struct rig *r, const char *type, uint8_t receiver, int value)
{
	const int cmd = rig_cmd_index(r, type);
	uint8_t val[8];
	uint8_t n = 0;

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;

	// Addition 72 (2026-12-12): RX-ANT (the RX ANT IN / OUT jacks) of the antenna in use,
	// the second byte of 12 aa rr on the IC-7610, 785x and 7760: the antenna as last
	// read goes out again with it. Only where the rig has sent that byte
	if (strcmp(type, RIG_RX_ANT) == 0) {
		const int ant_cmd = rig_cmd_index(r, "Antenna");
		const int rx = rx_index(r, ant_cmd, receiver);
		const struct radio_value *ant = rx >= 0 ? &r->st.rx[rx].antenna : &r->st.antenna;

		if (ant_cmd < 0 || !r->st.antenna_rx.valid)
			return RIG_ERR_UNSUPPORTED;
		if (value < 0 || value > 1 || !ant->valid)
			return RIG_ERR_RANGE;
		// The state is left to the rig's answer: the IC-7851 refuses 12 aa 01 (FA), and a
		// value put in ahead showed RX for a moment (2026-12-12)
		val[n++] = (uint8_t)ant->value;
		val[n++] = (uint8_t)value;
		return queue_set(r, ant_cmd, receiver, val, n, false, 0);
	}
	if (cmd < 0)
		return RIG_ERR_UNSUPPORTED;

	// Attenuator and preamp take only the values the rig file lists
	// (wfview offers them as a fixed choice; X6100: attenuator 0 or 20 dB)
	if (!value_listed(r, type, value))
		return RIG_ERR_RANGE;

	// Addition 50: a receiver's setting on the band exchange rig (IC-9700) goes to the
	// selected band (no receiver byte): for the other receiver it is selected first, as
	// operating that band on the rig does (a SUB control set MAIN's)
	if (r->xchg_capable && receiver <= 1 && receiver != (sub_is_selected(r) ? 1 : 0)) {
		const struct kind_entry *ke = kind_of(type);

		if (ke != NULL && ke->rx_field != 0 && r->xchg_band >= 0) {
			const uint8_t sel = receiver;	/* VFO Main/Sub Band 00 / 01, as the app's MAIN / SUB tap */
			const int rc = queue_set_u(r, r->xchg_band, 0, &sel, 1, false, receiver, false);

			if (rc != 0)
				return rc;
			r->st.rx_selected.valid = true;
			r->st.rx_selected.value = receiver;
			r->xchg_next_ms = 0;
		}
	}

	switch (r->kind[cmd]) {
	case K_BCD1:
	case K_SCOPE_MODE:
	case K_SCOPE_SPEED:
	case K_SCOPE_EDGE:
		// uchar: bcdEncodeChar
		if (value < 0 || value > 99)
			return RIG_ERR_RANGE;
		val[n++] = bcd_encode_char(value);
		break;
	case K_FILTER_WIDTH: {
		// The width in Hz to the rig's index, as the decode above (2026-11-18): AM 200 Hz
		// steps from 200, else 50 Hz steps to 500, then 100 Hz steps from 600
		const struct radio_mode *m = receiver_mode(r, receiver);
		int idx;

		if (m->valid && strcmp(m->name, "AM") == 0)
			idx = (value - 200 + 100) / 200;
		else if (value <= 500)
			idx = (value - 50 + 25) / 50;
		else
			idx = 10 + (value - 600 + 50) / 100;
		if (idx < 0 || idx > 49)
			return RIG_ERR_RANGE;
		val[n++] = bcd_encode_char(idx);
		break;
	}
	case K_BCD2:
		// ushort: bcdEncodeInt
		n = bcd_encode_int(value, val);
		if (n == 0)
			return RIG_ERR_RANGE;
		break;
	case K_BOOL:
	case K_SCOPE_HOLD:
		val[n++] = value != 0;
		break;
	case K_RAW1:
		val[n++] = (uint8_t)value;
		break;
	case K_MEM_CH:
		// Addition 18: a memory channel, two BCD bytes (5 -> 00 05), in the rig file's range
		if (value < r->def.cmds[cmd].min || value > r->def.cmds[cmd].max)
			return RIG_ERR_RANGE;
		n = bcd_encode_int(value, val);
		break;
	case K_FREQ_OFFSET_SET: {
		// Addition 55: the duplex offset in Hz (the rig takes 100 Hz steps, up to 99.9999 MHz),
		// three BCD bytes, 100 Hz digit first, as Read Freq Offset (0C) answers; read back
		const int u = value / 100;

		if (value < 0 || u > 999999)
			return RIG_ERR_RANGE;
		val[n++] = bcd_encode_char(u % 100);
		val[n++] = bcd_encode_char((u / 100) % 100);
		val[n++] = bcd_encode_char(u / 10000);
		{
			const int rc = queue_set(r, cmd, receiver, val, n, false, value);

			if (rc == 0)
				read_named(r, "Read Freq Offset");
			return rc;
		}
	}
	case K_SET_BCD1:
		// Addition 16: one BCD byte in the rig file's range (Voice TX Memory 0-8)
		if (value < 0 || value > 99)
			return RIG_ERR_RANGE;
		val[n++] = bcd_encode_char(value);
		break;
	case K_CW_PITCH:
		// Addition 14 (2026-11-28): Hz, 300-900 in 5 Hz steps, to the level the
		// decode above reads back (wfview: level = (Hz - 300) * 255 / 600)
		if (value < 300 || value > 900)
			return RIG_ERR_RANGE;
		n = bcd_encode_int((int)(((double)value - 300.0) * 255.0 / 600.0 + 0.5), val);
		return queue_set(r, cmd, receiver, val, n, false, 0);
	case K_KEY_SPEED:
		// Addition 14: WPM, 6-48, to the level as decoded (level = (WPM - 6) * 6.071)
		if (value < 6 || value > 48)
			return RIG_ERR_RANGE;
		n = bcd_encode_int((int)(((double)value - 6.0) * 6.071 + 0.5), val);
		return queue_set(r, cmd, receiver, val, n, false, 0);
	case K_ANTENNA: {
		// Addition 13: the antenna; its RX-ANT byte as last read, where the rig sends one
		const int rx = rx_index(r, cmd, receiver);
		const struct radio_value *ant_rx = rx >= 0 ? &r->st.rx[rx].antenna_rx : &r->st.antenna_rx;

		if (value < r->def.cmds[cmd].min || value > r->def.cmds[cmd].max)
			return RIG_ERR_RANGE;
		val[n++] = (uint8_t)value;
		if (r->st.antenna_rx.valid)
			val[n++] = (uint8_t)(ant_rx->valid ? ant_rx->value : 0);
		return queue_set(r, cmd, receiver, val, n, false, 0);
	}
	case K_DTCS: {
		// Addition 29: polarity * 1000 + code, as decoded (0-3; code 0-777)
		const int pol = value / 1000;
		const int code = value % 1000;

		if (value < 0 || pol > 3 || code > 777)
			return RIG_ERR_RANGE;
		val[n++] = (uint8_t)(((pol >> 1) << 4) | (pol & 1));
		val[n++] = bcd_encode_char(code / 100);
		val[n++] = bcd_encode_char(code % 100);
		return queue_set(r, cmd, receiver, val, n, false, 0);
	}
	case K_TONE:
		// Addition 22: tenths of a Hz, the CTCSS range 67.0-254.1 Hz, as decoded (the
		// rig file's range is not in Hz)
		if (value < 670 || value > 2541)
			return RIG_ERR_RANGE;
		val[n++] = 0x00;
		val[n++] = bcd_encode_char(value / 100);
		val[n++] = bcd_encode_char(value % 100);
		return queue_set(r, cmd, receiver, val, n, false, 0);
	case K_RIT: {
		// Addition 13: Hz, -9999 to +9999, as decoded (the rig file's range is not in Hz)
		const int hz = value < 0 ? -value : value;

		if (hz > 9999)
			return RIG_ERR_RANGE;
		val[n++] = bcd_encode_char(hz % 100);
		val[n++] = bcd_encode_char(hz / 100);
		val[n++] = (uint8_t)(value < 0 ? 0x01 : 0x00);
		return queue_set(r, cmd, receiver, val, n, false, 0);
	}
	case K_SCOPE_REF: {
		// Addition 10 (2026-11-28): tenths of a dB, -30.0 to +30.0 in 0.5 dB steps,
		// as decoded: 10 / 1 dB, 0.1 dB / 0, sign (-12.5 dB = 12 50 01)
		const int tenths = value < 0 ? -value : value;

		if (tenths > 300 || tenths % 5 != 0)
			return RIG_ERR_RANGE;
		n = bcd_encode_int(tenths * 10, val);
		val[n++] = (uint8_t)(value < 0 ? 0x01 : 0x00);
		return queue_set(r, cmd, receiver, val, n, false, 0);
	}
	case K_SCOPE_RX_OTHER: {
		// VBW, RBW, Center Type: no read-back after a set (wfview), so the model
		// shows the new value at once
		struct radio_value *v = scope_other(r, cmd, receiver);
		int rc;

		if (v == NULL || value < 0 || value > 9)
			return RIG_ERR_RANGE;
		val[n++] = bcd_encode_char(value);
		rc = queue_set(r, cmd, receiver, val, n, true, value);
		if (rc == 0) {
			v->valid = true;
			v->value = value;
			if (r->ev.changed != NULL)
				r->ev.changed(r->ev.ctx, RADIO_CHG_SCOPE_CFG);
		}
		return rc;
	}
	default:
		return RIG_ERR_UNSUPPORTED;
	}

	return queue_set(r, cmd, receiver, val, n, true, value);
}

//
// Scope span: half span in Hz, must be one of the rig file spans
//

int rig_set_span(struct rig *r, uint8_t receiver, uint32_t half_span_hz)
{
	const int cmd = rig_cmd_index(r, "Scope Span");
	uint8_t val[8];
	uint8_t n;
	bool known = false;
	size_t i;

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	for (i = 0; i < r->def.n_spans; i++) {
		if (r->def.spans[i].freq == half_span_hz)
			known = true;
	}
	if (!known)
		return RIG_ERR_RANGE;

	n = freq_payload(half_span_hz, val);
	return queue_set(r, cmd, receiver, val, n, false, 0);
}

//
// CW text (addition 16, 2026-11-28): Send CW, 17 + up to 30 characters a frame, as
// wfview; 17 FF stops the rig sending
//

// The characters an Icom keys (CI-V reference, 17): letters, digits, space and / ? .
// , - = + @ ' ( ) ; lower case goes up, the rest is dropped
static bool cw_char(int c)
{
	return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || strchr("/?.,-=+@'()", c) != NULL;
}

int rig_send_cw(struct rig *r, const char *text)
{
	const int cmd = rig_cmd_index(r, "Send CW");
	struct rig_item it;
	uint8_t n = 0;

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	if (cmd < 0 || !r->def.cmds[cmd].set)
		return RIG_ERR_UNSUPPORTED;
	for (const char *p = text; *p != '\0' && n < 30; p++) {
		const int c = *p >= 'a' && *p <= 'z' ? *p - 'a' + 'A' : (unsigned char)*p;

		if (c != '\0' && cw_char(c))
			it.val[n++] = (uint8_t)c;
	}
	if (n == 0)
		return RIG_ERR_RANGE;

	// Not unique: the frames of a longer text go out in order, after the sets waiting
	it.cmd = cmd;
	it.receiver = 0;
	it.recurring = false;
	it.has_value = true;
	it.value = 0;
	it.range_check = false;
	it.arg = false;
	it.vlen = n;
	rig_queue_add(r, RIG_PRIO_IMMEDIATE, &it, false);
	return 0;
}

int rig_stop_cw(struct rig *r)
{
	const int cmd = rig_cmd_index(r, "Send CW");
	const uint8_t stop = 0xff;

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	// Unique: the text still waiting goes too
	return queue_set(r, cmd, 0, &stop, 1, false, 0);
}

//
// Memory channels (addition 18)
//

// Addition 54 (2026-12-06): a rig whose memory layout starts with a group (MemFormat 'a':
// the IC-9700 a group per band, 01 2 m, 02 70 cm, 03 1.2 GHz; the IC-705 / 905 groups
// 00-99) asks a channel with its group first (1A 00 <group> <channel>); without it the
// IC-9700 refused every read. On a band group rig the group is MAIN's band's (the rig
// file's band Group), else the first group; a new group empties the table. The group
// field's length in *len, -1 none
static int mem_group_now(struct rig *r, size_t *len)
{
	const struct rig_memfield *a = NULL;
	int g = 0;

	for (size_t f = 0; f < r->def.n_memfmt; f++)
		if (r->def.memfmt[f].spec == 'a')
			a = &r->def.memfmt[f];
	if (a == NULL || a->pos != 1 || (a->len != 1 && a->len != 2))
		return -1;
	*len = (size_t)a->len;
	if (r->st.rx[0].freq_valid[0])
		g = rigfile_band_group(&r->def, r->st.rx[0].freq_hz[0]);
	if (g < 1 || (r->def.mem_groups > 0 && g > r->def.mem_groups))
		g = a->len == 1 ? 1 : 0;
	// Addition 62: another band's memories browsed (IC-9700) until the band changes
	if (r->mem_group_user >= 0 && a->len == 1 && g != r->mem_group_band)
		r->mem_group_user = -1;
	if (r->mem_group_user >= 0)
		g = r->mem_group_user;	/* addition 60: the one picked with GROUP */
	if (g != r->mem_group) {
		memset(r->mem, 0, sizeof(r->mem));
		r->mem_group = g;
		r->mem_seq++;
	}
	r->st.mem_group.valid = true;
	r->st.mem_group.value = g;
	return g;
}

//
// Addition 60 (2026-12-10): GROUP down / up on a rig with Memory Group (08 A0: IC-705,
// IC-905, groups 00-99). The rig is set to the group (two BCD bytes, as the group in the
// memory reads; Max=100 in the rig file needs two) and the channels are read from it.
// The command is set only: a group changed on the rig itself is not seen. Without it (the
// IC-9700: a group per band) the group follows MAIN's band
//

int rig_memory_group_step(struct rig *r, int dir)
{
	const int cmd = rig_cmd_index(r, "Memory Group");
	const int first = 0;
	const int count = r->def.mem_groups > 0 ? r->def.mem_groups : 1;
	size_t glen = 0;
	int g;
	struct rig_item it;

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	if (mem_group_now(r, &glen) < 0)
		return RIG_ERR_UNSUPPORTED;

	// Addition 62 (2026-12-10): a group per band (IC-9700: 01 2 m, 02 70 cm, 03 23 cm, no
	// Memory Group): GROUP browses another band's memories, nothing is sent; the group
	// follows the band again once MAIN's band changes. A channel picked from it takes the
	// band there first (rig_select_memory)
	if (glen == 1 && (cmd < 0 || !r->def.cmds[cmd].set) && r->def.mem_groups > 1) {
		const int band = r->mem_group;	/* the band's, or the one browsed */

		g = ((band - 1 + (dir < 0 ? -1 : 1)) % r->def.mem_groups + r->def.mem_groups) % r->def.mem_groups + 1;
		if (r->mem_group_user < 0)
			r->mem_group_band = band;
		r->mem_group_user = g == r->mem_group_band ? -1 : g;
		(void)mem_group_now(r, &glen);
		r->chg_extra |= RADIO_CHG_RIG;
		return 0;
	}
	if (cmd < 0 || !r->def.cmds[cmd].set || glen != 2)
		return RIG_ERR_UNSUPPORTED;
	g = r->mem_group - first + (dir < 0 ? -1 : 1);
	g = first + (g % count + count) % count;	/* round */
	r->mem_group_user = g;
	(void)mem_group_now(r, &glen);	/* a new group: the table empties */

	memset(&it, 0, sizeof(it));
	it.cmd = cmd;
	it.has_value = true;
	it.value = g;
	it.range_check = false;
	it.val[0] = bcd_encode_char(g / 100);
	it.val[1] = bcd_encode_char(g % 100);
	it.vlen = 2;
	rig_queue_add(r, RIG_PRIO_IMMEDIATE, &it, false);
	r->chg_extra |= RADIO_CHG_RIG;
	return 0;
}

int rig_read_memory(struct rig *r, int channel)
{
	const int cmd = rig_cmd_index(r, "Memory Contents");
	struct rig_item it;

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	if (cmd < 0 || !r->def.cmds[cmd].get || r->def.n_memfmt == 0)
		return RIG_ERR_UNSUPPORTED;
	if (channel < r->def.mem_start || channel >= r->def.mem_start + r->def.memories ||
			channel - r->def.mem_start >= RIG_MAX_MEMORIES)
		return RIG_ERR_RANGE;

	// A get with the channel as its argument (1A 00 00 05); not unique, so the reads of
	// several channels all go out
	it.cmd = cmd;
	it.receiver = 0;
	it.recurring = false;
	it.has_value = false;
	it.value = channel;
	it.range_check = false;
	it.arg = true;
	{
		size_t glen = 0;
		const int g = mem_group_now(r, &glen);
		uint8_t n = 0;

		if (g >= 0 && glen == 2)
			it.val[n++] = bcd_encode_char(g / 100);	/* addition 54: the group first */
		if (g >= 0)
			it.val[n++] = bcd_encode_char(g % 100);
		n = (uint8_t)(n + bcd_encode_int(channel, it.val + n));
		it.vlen = n;
	}
	rig_queue_add(r, RIG_PRIO_IMMEDIATE, &it, false);
	return 0;
}

// Addition 62: a channel of a browsed band (IC-9700) is the selected band's to the rig (08
// selects in the band selected): that band first. The receiver already on it (SUB) is
// selected; else MAIN goes to the channel's frequency (read before). RIG_ERR_RANGE when
// the channel's frequency is not known yet
static int mem_band_first(struct rig *r, int channel)
{
	size_t glen = 0;
	const int g = mem_group_now(r, &glen);
	const int band = r->st.rx[0].freq_valid[0] ? rigfile_band_group(&r->def, r->st.rx[0].freq_hz[0]) : 0;
	struct radio_memory m;

	if (r->mem_group_user < 0 || glen != 1 || g == band)
		return 0;
	if (r->st.rx[1].freq_valid[0] && rigfile_band_group(&r->def, r->st.rx[1].freq_hz[0]) == g)
		return rig_set_value(r, "VFO Main/Sub Band", 0, sub_is_selected(r) ? 0 : 1);
	if (!rig_get_memory(r, channel, &m) || m.empty || m.freq_hz == 0)
		return RIG_ERR_RANGE;
	return rig_set_freq(r, 0, m.freq_hz);
}

int rig_select_memory(struct rig *r, int channel)
{
	const int rc = mem_band_first(r, channel);

	if (rc != 0)
		return rc;
	return rig_set_value(r, "Memory Mode", 0, channel);
}

bool rig_get_memory(const struct rig *r, int channel, struct radio_memory *out)
{
	const int idx = channel - r->def.mem_start;

	if (idx < 0 || idx >= RIG_MAX_MEMORIES || !r->mem[idx].valid)
		return false;
	*out = r->mem[idx];
	return true;
}


int rig_memory_action(struct rig *r, int channel, const char *action)
{
	const int cmd = rig_cmd_index(r, action);
	const int sel = rig_cmd_index(r, "Memory Mode");
	uint8_t val[4];
	uint8_t n;
	int rc;

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	if (cmd < 0 || r->kind[cmd] != K_ACTION || !r->def.cmds[cmd].set || sel < 0)
		return RIG_ERR_UNSUPPORTED;

	// The select and the action not unique: a later select (another action on another
	// channel) must not take the place of this one, which would put this action before
	// its select. Sets at Immediate keep their order (addition 12)
	rc = mem_band_first(r, channel);	/* addition 62: a browsed band's channel */
	if (rc != 0)
		return rc;
	n = bcd_encode_int(channel, val);
	rc = queue_set_u(r, sel, 0, val, n, true, channel, false);
	if (rc != 0)
		return rc;

	// 2026-12-12 (IC-9700 trace): selecting a channel (08 ch) puts the rig in memory mode,
	// where MW (09) copies the VFO it no longer shows: refused (FA) on a blank channel,
	// and the rig was left there. MW goes in VFO mode, after VFO Mode (07): the channel
	// stays selected and gets the VFO. Memory Clear and Memory to VFO act in memory mode,
	// then VFO Mode takes the rig back to its VFO. VFO Mode or wfview's VFO Mode Select (07)
	{
		const int vm = vfo_mode_cmd(r);
		const bool back = vm >= 0;

		if (back && strcmp(action, "Memory Write") == 0) {
			rc = queue_set_u(r, vm, 0, &C_NO_DATA, 0, false, 0, false);
			if (rc != 0)
				return rc;
			return queue_set_u(r, cmd, 0, &C_NO_DATA, 0, false, 0, false);
		}
		// Addition 85 (2026-12-22, IC-7110 on the radio: a channel cleared from wfba2 stayed):
		// the IC-7110 manual has 08 alone "selects the Memory mode" and 08 ch "selects the
		// Memory channel", 0B "clears the selected Memory channel"; the select left the rig
		// in VFO mode, so the memory mode first, as the IC-9700 enters it with the select
		rc = queue_set_u(r, sel, 0, &C_NO_DATA, 0, false, 0, false);
		if (rc != 0)
			return rc;
		rc = queue_set_u(r, cmd, 0, &C_NO_DATA, 0, false, 0, false);
		if (rc != 0 || !back)
			return rc;
		return queue_set_u(r, vm, 0, &C_NO_DATA, 0, false, 0, false);
	}
}

//
// Scope fixed edges (addition 20): 27 1E range edge [low(5) high(5)]
//

static bool edge_ok(const struct rig *r, int range, int edge)
{
	return range >= 1 && (size_t)range <= r->def.n_edge_ranges && range <= RIG_MAX_EDGE_RANGES &&
		edge >= 1 && edge <= 4;
}

int rig_read_fixed_edge(struct rig *r, int range, int edge)
{
	const int cmd = rig_cmd_index(r, "Scope Fixed Edge Freq");
	struct rig_item it;

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	if (cmd < 0 || !r->def.cmds[cmd].get)
		return RIG_ERR_UNSUPPORTED;
	if (!edge_ok(r, range, edge))
		return RIG_ERR_RANGE;

	// A get with the range and edge as its argument; not unique (several edges)
	it.cmd = cmd;
	it.receiver = 0;
	it.recurring = false;
	it.has_value = false;
	it.value = 0;
	it.range_check = false;
	it.arg = true;
	it.val[0] = bcd_encode_char(range);
	it.val[1] = bcd_encode_char(edge);
	it.vlen = 2;
	rig_queue_add(r, RIG_PRIO_IMMEDIATE, &it, false);
	return 0;
}

int rig_set_fixed_edge(struct rig *r, int range, int edge, uint64_t low_hz, uint64_t high_hz)
{
	const int cmd = rig_cmd_index(r, "Scope Fixed Edge Freq");
	uint64_t r_low;
	uint64_t r_high;
	uint8_t val[2 + 6 + 6];
	uint8_t n = 0;
	int rc;

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	if (cmd < 0 || !r->def.cmds[cmd].set)
		return RIG_ERR_UNSUPPORTED;
	if (!edge_ok(r, range, edge) || !rigfile_edge_range_hz(&r->def, range, &r_low, &r_high))
		return RIG_ERR_RANGE;
	if (low_hz >= high_hz || low_hz < r_low || high_hz > r_high)
		return RIG_ERR_RANGE;

	val[n++] = bcd_encode_char(range);
	val[n++] = bcd_encode_char(edge);
	n = (uint8_t)(n + freq_payload(low_hz, val + n));
	n = (uint8_t)(n + freq_payload(high_hz, val + n));

	// Not unique: a set of another edge must not take this one's place; read back with
	// its argument (the plain read-back, 27 1E alone, the rig would refuse)
	rc = queue_set_u(r, cmd, 0, val, n, false, 0, false);
	if (rc == 0)
		rig_read_fixed_edge(r, range, edge);
	return rc;
}

bool rig_get_fixed_edge(const struct rig *r, int range, int edge, struct radio_scope_edge *out)
{
	if (range < 1 || range > RIG_MAX_EDGE_RANGES || edge < 1 || edge > 4 || !r->edge[range - 1][edge - 1].valid)
		return false;
	*out = r->edge[range - 1][edge - 1];
	return true;
}

//
// Band stacking register (addition 39): 1A 01 band 01, the band's latest register
//

int rig_read_band_stack(struct rig *r, int bsr)
{
	const int cmd = rig_cmd_index(r, "Band Stacking Reg");
	struct rig_item it;

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	if (cmd < 0 || !r->def.cmds[cmd].get)
		return RIG_ERR_UNSUPPORTED;
	if (bsr < 1 || bsr > 99)
		return RIG_ERR_RANGE;

	// A get with the band and the register as its argument; unique, a later band key
	// takes the place of one still waiting
	it.cmd = cmd;
	it.receiver = 0;
	it.recurring = false;
	it.has_value = false;
	it.value = 0;
	it.range_check = false;
	it.arg = true;
	it.val[0] = bcd_encode_char(bsr);
	it.val[1] = 0x01;
	it.vlen = 2;
	rig_queue_add(r, RIG_PRIO_IMMEDIATE, &it, true);
	return 0;
}

// Addition 57: one register (1-3) of a band, for the register list; not unique, so the
// three reads of a list all go out (the band key's read above stays unique)
int rig_read_band_stack_reg(struct rig *r, int bsr, int reg)
{
	const int cmd = rig_cmd_index(r, "Band Stacking Reg");
	struct rig_item it;

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	if (cmd < 0 || !r->def.cmds[cmd].get)
		return RIG_ERR_UNSUPPORTED;
	if (bsr < 1 || bsr > 99 || reg < 1 || reg > 3)
		return RIG_ERR_RANGE;

	memset(&it, 0, sizeof(it));
	it.cmd = cmd;
	it.arg = true;
	it.val[0] = bcd_encode_char(bsr);
	it.val[1] = bcd_encode_char(reg);
	it.vlen = 2;
	rig_queue_add(r, RIG_PRIO_IMMEDIATE, &it, false);
	return 0;
}

//
// One-off read of a command
//

int rig_get(struct rig *r, const char *type, uint8_t receiver)
{
	struct rig_item it;

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;

	it.cmd = rig_cmd_index(r, type);
	if (it.cmd < 0)
		return RIG_ERR_UNSUPPORTED;
	it.receiver = receiver;
	it.recurring = false;
	it.has_value = false;
	it.value = 0;
	it.range_check = false;
	it.arg = false;
	it.vlen = 0;
	rig_queue_add(r, RIG_PRIO_IMMEDIATE, &it, true);
	return 0;
}

//
// PTT (phase 5): Transceiver Status at priority Immediate, not unique,
// as MainController::setPTT() queue->add(priorityImmediate, ...)
//

static int ptt_item(struct rig *r, bool on, struct rig_item *it)
{
	const int cmd = rig_cmd_index(r, "Transceiver Status");

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	if (cmd < 0 || !r->def.cmds[cmd].set)
		return RIG_ERR_UNSUPPORTED;

	it->cmd = cmd;
	it->receiver = 0;
	it->recurring = false;
	it->has_value = true;
	it->value = on ? 1 : 0;
	it->range_check = false;
	it->arg = false;
	it->vlen = 1;
	it->val[0] = on ? 1 : 0;
	return 0;
}

int rig_ptt(struct rig *r, bool on)
{
	struct rig_item it;
	const int rc = ptt_item(r, on, &it);

	if (rc != 0)
		return rc;
	rig_queue_add(r, RIG_PRIO_IMMEDIATE, &it, false);
	return 0;
}

//
// PTT off sent at once, bypassing the scheduler (session shutdown while keyed)
//

int rig_ptt_off_now(struct rig *r)
{
	struct rig_item it;
	const int rc = ptt_item(r, false, &it);

	if (rc != 0)
		return rc;
	send_item(r, &it);
	return 0;
}

// Addition 95: see rig.h
void rig_sets_only(struct rig *r)
{
	r->q[RIG_PRIO_IMMEDIATE].n = 0;
}

bool rig_set_now(struct rig *r)
{
	struct rig_queue_slot *s = &r->q[RIG_PRIO_IMMEDIATE];

	while (s->n > 0) {
		const struct rig_item it = s->items[--s->n];

		if (it.has_value) {
			send_item(r, &it);
			return true;
		}
	}
	return false;
}

bool rig_has_ptt(const struct rig *r)
{
	const int cmd = rig_cmd_index(r, "Transceiver Status");

	return r->have_caps && cmd >= 0 && r->def.cmds[cmd].set;
}

//
// Addition 61 (2026-12-10): a band stacking register picked from the list brings its tone
// and duplex too, not only its frequency and mode (wfview leaves them): the tone mode (Tone
// Squelch Type on the IC-9700 / 705 / 905, Repeater Tone / TSQL on HF rigs), the tone and
// TSQL frequencies, and duplex with its offset where the register holds them. Queued after
// the frequency and mode the client set first; what the rig file lacks is left out
//

static bool can_set(const struct rig *r, const char *type)
{
	const int cmd = rig_cmd_index(r, type);

	return cmd >= 0 && r->def.cmds[cmd].set;
}

int rig_band_stack_apply(struct rig *r, uint8_t receiver, const struct radio_band_stack *b)
{
	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	if (b == NULL || !b->valid)
		return RIG_ERR_RANGE;
	if (b->tone_valid) {
		if (can_set(r, "Tone Squelch Type")) {
			(void)rig_set_value(r, "Tone Squelch Type", receiver, b->tone_mode);
		} else {
			if (can_set(r, "Repeater Tone"))
				(void)rig_set_value(r, "Repeater Tone", receiver, b->tone_mode == 1 ? 1 : 0);
			if (can_set(r, "Repeater TSQL"))
				(void)rig_set_value(r, "Repeater TSQL", receiver, b->tone_mode == 2 ? 1 : 0);
		}
	}
	if (b->tone_tenths >= 670 && b->tone_tenths <= 2541 && can_set(r, "Tone Frequency"))
		(void)rig_set_value(r, "Tone Frequency", receiver, b->tone_tenths);
	if (b->tsql_tenths >= 670 && b->tsql_tenths <= 2541 && can_set(r, "TSQL Frequency"))
		(void)rig_set_value(r, "TSQL Frequency", receiver, b->tsql_tenths);
	if (b->dup_valid && can_set(r, "Split/Duplex")) {
		(void)rig_set_value(r, "Split/Duplex", receiver, 0x10 + b->duplex);	/* 10 simplex, 11 -, 12 + */
		if (b->duplex != 0 && b->offset_hz > 0 && can_set(r, "Send Freq Offset"))
			(void)rig_set_value(r, "Send Freq Offset", receiver, (int)b->offset_hz);
	}
	return 0;
}

//
// Addition 64 (2026-12-10): D-STAR UR / R1 / R2 set (1F 01, three 8-character fields, as
// the rig answers them: an IC-9700 trace), the route the client built (core/dv.c), and
// read back after the set. The one D-STAR set: MY and the TX message stay the rig's
//

int rig_set_dv_tx(struct rig *r, const char *ur, const char *r1, const char *r2)
{
	const int cmd = rig_cmd_index(r, "DV TX Call");
	const char *const f[3] = { ur, r1, r2 };
	uint8_t val[24];

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	if (cmd < 0 || !r->def.cmds[cmd].set)
		return RIG_ERR_UNSUPPORTED;
	for (size_t k = 0; k < 3; k++) {
		size_t i = 0;

		for (; f[k] != NULL && f[k][i] != '\0' && i < 8; i++) {
			const unsigned char ch = (unsigned char)f[k][i];

			if (ch < 0x20 || ch > 0x7e)
				return RIG_ERR_RANGE;	/* printable ASCII only: never an FA-FF byte */
			val[k * 8 + i] = ch;
		}
		for (; i < 8; i++)
			val[k * 8 + i] = ' ';
	}
	return queue_set(r, cmd, 0, val, sizeof(val), false, 0);
}

//
// Addition 68 (2026-12-11): a memory channel written as the client gives it, its bytes as
// the rig answered them for another channel (radio_memory.raw), only the channel number
// put in (MemFormat b; the group, a, as read). Moving and inserting channels so keeps
// every field the rig holds (tone, duplex, DV call signs, name) without encoding them. An
// empty one (FF after the channel) is cleared. Read back after
//

int rig_write_memory_raw(struct rig *r, int channel, const uint8_t *raw, size_t len)
{
	const int cmd = rig_cmd_index(r, "Memory Contents");
	const struct rig_memfield *b = NULL;
	struct rig_item it;
	int slot = -1;
	size_t after;

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	if (cmd < 0 || !r->def.cmds[cmd].set || r->def.n_memfmt == 0)
		return RIG_ERR_UNSUPPORTED;
	if (channel < r->def.mem_start || channel >= r->def.mem_start + r->def.memories || raw == NULL ||
			len == 0 || len > RADIO_MEM_RAW)
		return RIG_ERR_RANGE;
	for (size_t f = 0; f < r->def.n_memfmt; f++)
		if (r->def.memfmt[f].spec == 'b')
			b = &r->def.memfmt[f];
	if (b == NULL || (b->len != 1 && b->len != 2) || (size_t)(b->pos - 1 + b->len) > len)
		return RIG_ERR_UNSUPPORTED;
	after = (size_t)(b->pos - 1 + b->len);

	// Empty: cleared, as M-CLR
	if (len <= after || raw[after] == 0xff)
		return rig_memory_action(r, channel, "Memory Clear");

	for (int i = 0; i < 8 && slot < 0; i++)
		if (!r->memw[i].used)
			slot = i;
	if (slot < 0)
		return RIG_ERR_BUSY;
	memcpy(r->memw[slot].d, raw, len);
	r->memw[slot].n = (uint8_t)len;
	if (b->len == 1) {
		r->memw[slot].d[b->pos - 1] = bcd_encode_char(channel % 100);
	} else {
		r->memw[slot].d[b->pos - 1] = bcd_encode_char(channel / 100);
		r->memw[slot].d[b->pos] = bcd_encode_char(channel % 100);
	}
	r->memw[slot].used = true;

	memset(&it, 0, sizeof(it));
	it.cmd = cmd;
	it.has_value = true;
	it.value = slot;
	it.vlen = 0;
	rig_queue_add(r, RIG_PRIO_IMMEDIATE, &it, false);
	return rig_read_memory(r, channel);
}

//
// Addition 84 (2026-12-22): a memory channel edited in place (rig.h). The record is the
// channel's own as read; an empty channel gets a new one from the rig file's layout (blank
// calls and name, 88.5 Hz tones, DTCS 023). The fields given are put in by the rig
// file's MemFormat (f frequency, g mode, h filter, i data, j / k tone type low, n tone,
// o TSQL, z name) and, with split off, into the second set too (F G H I J K N O: the
// IC-705 / 7110 manuals ask for the same data there). Written as Memory Contents, read back.
// Before this a channel was made by tuning, MW, then naming (IC-7110 on the radio). Addition
// 83's name write is this with the name alone
//

static bool tenths_ok(int v)
{
	return v >= 670 && v <= 2541;
}

static void put_field(uint8_t *d, char spec, size_t n, const struct radio_mem_edit *e)
{
	switch (spec) {
	case 'f':
	case 'F':
		if (e->freq_hz > 0) {	/* BCD, least significant first, as long as the field */
			uint64_t hz = e->freq_hz;

			for (size_t k = 0; k < n; k++) {
				d[k] = (uint8_t)(hz % 10u);
				hz /= 10u;
				d[k] = (uint8_t)(d[k] | (hz % 10u) << 4);
				hz /= 10u;
			}
		}
		break;
	case 'g':
	case 'G':
		if (e->mode_reg >= 0)
			d[0] = bcd_encode_char(e->mode_reg);
		break;
	case 'h':
	case 'H':
		if (e->filter >= 1)
			d[0] = bcd_encode_char(e->filter);
		break;
	case 'i':
	case 'I':
		if (e->data >= 0)
			d[0] = bcd_encode_char(e->data);
		break;
	case 'k':
	case 'K':	/* HF: data high, tone type low */
		if (e->data >= 0)
			d[0] = (uint8_t)((d[0] & 0x0f) | (e->data & 0x0f) << 4);
		if (e->tone_type >= 0)
			d[0] = (uint8_t)((d[0] & 0xf0) | (e->tone_type & 0x0f));
		break;
	case 'j':
	case 'J':	/* VHF / UHF: duplex high (kept), tone type low */
		if (e->tone_type >= 0)
			d[0] = (uint8_t)((d[0] & 0xf0) | (e->tone_type & 0x0f));
		break;
	case 'n':
	case 'N':
	case 'o':
	case 'O': {	/* 00, hundreds and tens, units and tenths */
		const int v = spec == 'n' || spec == 'N' ? e->tone_tenths : e->tsql_tenths;

		if (n == 3 && v > 0) {
			d[0] = 0x00;
			d[1] = bcd_encode_char(v / 100);
			d[2] = bcd_encode_char(v % 100);
		}
		break;
	}
	case 'z':
		if (e->set_name) {
			size_t k = 0;

			for (; e->name[k] != '\0' && k < n; k++)
				d[k] = (uint8_t)e->name[k];
			for (; k < n; k++)
				d[k] = ' ';
		}
		break;
	default:
		break;
	}
}

int rig_write_memory_edit(struct rig *r, int channel, const struct radio_mem_edit *e)
{
	const int idx = channel - r->def.mem_start;
	const struct radio_memory *tpl = NULL;
	uint8_t d[RADIO_MEM_RAW];
	size_t len = 0;
	bool split = false;
	bool fresh;

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	if (e == NULL || idx < 0 || idx >= r->def.memories || idx >= RIG_MAX_MEMORIES || r->def.n_memfmt == 0)
		return RIG_ERR_RANGE;

	// What is given must be right: a mode of the rig file, a CTCSS tone, printable ASCII
	if (e->mode_reg >= 0) {
		bool known = false;

		for (size_t k = 0; k < r->def.n_modes; k++)
			known = known || r->def.modes[k].reg == e->mode_reg;
		if (!known)
			return RIG_ERR_RANGE;
	}
	if ((e->filter >= 0 && (e->filter < 1 || e->filter > 3)) || (e->data >= 0 && e->data > 3) ||
			(e->tone_type >= 0 && e->tone_type > 9) ||
			(e->tone_tenths >= 0 && !tenths_ok(e->tone_tenths)) ||
			(e->tsql_tenths >= 0 && !tenths_ok(e->tsql_tenths)))
		return RIG_ERR_RANGE;
	if (e->set_name) {
		for (size_t k = 0; e->name[k] != '\0'; k++)
			if ((unsigned char)e->name[k] < 0x20 || (unsigned char)e->name[k] > 0x7e)
				return RIG_ERR_RANGE;	/* never an FA-FF byte */
	}

	// The record to edit: the channel's own, else a new one from the rig file's layout. Not
	// another channel's (2026-12-22, the fakerig run): its duplex offset, DTCS code and UR / R1
	// / R2 came along into the new channel
	fresh = !(r->mem[idx].valid && !r->mem[idx].empty && r->mem[idx].raw_len > 0);
	if (!fresh)
		tpl = &r->mem[idx];
	if (tpl != NULL) {
		len = tpl->raw_len;
		memcpy(d, tpl->raw, len);
	} else {
		size_t glen = 0;
		const int g = mem_group_now(r, &glen);

		for (size_t f = 0; f < r->def.n_memfmt; f++) {
			const size_t end = (size_t)(r->def.memfmt[f].pos - 1 + r->def.memfmt[f].len);

			if (end > len)
				len = end;
		}
		if (len == 0 || len > sizeof(d))
			return RIG_ERR_UNSUPPORTED;
		memset(d, 0, len);
		for (size_t f = 0; f < r->def.n_memfmt; f++) {	/* the group in use, names blank */
			const struct rig_memfield *mf = &r->def.memfmt[f];

			if (mf->spec == 'a' && (size_t)mf->len == glen && g >= 0) {
				if (glen == 1) {
					d[mf->pos - 1] = bcd_encode_char(g % 100);
				} else if (glen == 2) {
					d[mf->pos - 1] = bcd_encode_char(g / 100);
					d[mf->pos] = bcd_encode_char(g % 100);
				}
			}
			if (mf->spec == 't' || mf->spec == 'u' || mf->spec == 'v' || mf->spec == 'z' ||
					mf->spec == 'T' || mf->spec == 'U' || mf->spec == 'V' || mf->spec == 'Z')
				memset(d + mf->pos - 1, ' ', (size_t)mf->len);
			// Valid values where zero is none: tones 88.5 Hz, DTCS code 023 (the rigs' own
			// defaults); offset, duplex and digital squelch stay zero (none)
			if ((mf->spec == 'n' || mf->spec == 'o' || mf->spec == 'N' || mf->spec == 'O') && mf->len == 3) {
				d[mf->pos] = 0x08;
				d[mf->pos + 1] = 0x85;
			}
			if ((mf->spec == 'q' || mf->spec == 'Q') && mf->len == 2)
				d[mf->pos] = 0x23;
		}
	}

	for (size_t f = 0; f < r->def.n_memfmt; f++) {
		const struct rig_memfield *mf = &r->def.memfmt[f];
		const size_t i = (size_t)mf->pos - 1;

		if (mf->spec == 'd' && i < len) {
			if (fresh)
				d[i] = 0x00;	/* a new channel: split off, no scan select */
			split = (d[i] >> 4) != 0;
		}
	}
	for (size_t f = 0; f < r->def.n_memfmt; f++) {
		const struct rig_memfield *mf = &r->def.memfmt[f];
		const size_t i = (size_t)mf->pos - 1;
		const size_t n = (size_t)mf->len;

		if (i + n > len)
			continue;
		if (mf->spec == 'z' && fresh && !e->set_name)
			memset(d + i, ' ', n);	/* another channel's name: not this one's */
		if (mf->spec >= 'A' && mf->spec <= 'Z' && split)
			continue;		/* split on: the TX set is the user's own */
		if (mf->spec == 'z' && e->set_name && strlen(e->name) > n)
			return RIG_ERR_RANGE;
		put_field(d + i, mf->spec, n, e);
	}
	return rig_write_memory_raw(r, channel, d, len);
}

//
// Addition 83 (2026-12-22): a channel's name (rig.h), now addition 84's edit with the
// name alone. The channel must hold something: a name alone makes no channel
//

int rig_write_memory_name(struct rig *r, int channel, const char *name)
{
	const int idx = channel - r->def.mem_start;
	struct radio_mem_edit e;

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	if (name == NULL || idx < 0 || idx >= r->def.memories || idx >= RIG_MAX_MEMORIES ||
			strlen(name) >= sizeof(e.name))
		return RIG_ERR_RANGE;
	if (!r->mem[idx].valid || r->mem[idx].empty || r->mem[idx].raw_len == 0)
		return RIG_ERR_UNSUPPORTED;	/* write the channel first (MW), then name it */
	memset(&e, 0, sizeof(e));
	e.mode_reg = e.filter = e.data = e.tone_type = e.tone_tenths = e.tsql_tenths = -1;
	e.set_name = true;
	snprintf(e.name, sizeof(e.name), "%s", name);
	return rig_write_memory_edit(r, channel, &e);
}

//
// 2026-12-12 (IC-9700 trace): WRITE stores what the rig is on, not the VFO. MW (09) copies
// the VFO, and in DR the repeater the rig is on is not in its VFO: 08 ch, 07, 09 stored the
// VFO's FM frequency. Here the channel's record is made from the current state as read
// (frequency, mode, filter, data, duplex and offset, tone / TSQL / DTCS, UR / R1 / R2) on
// the rig file's MemFormat, over a channel already read as the template (the target's own
// when it holds one, so its name and other fields stay), and written as Memory Contents
//

// One value's tone and duplex fields from the receiver, then the rig-wide ones
static const struct radio_value *rx_or(const struct radio_value *rx, const struct radio_value *all)
{
	return rx->valid ? rx : all;
}

int rig_write_memory_current(struct rig *r, int channel)
{
	const int act = r->st.rx_absolute && sub_is_selected(r) ? 1 : 0;
	const struct radio_rx *rx = &r->st.rx[act];
	const struct radio_memory *tpl = NULL;
	const int idx = channel - r->def.mem_start;
	const struct radio_value *tone_type = rx_or(&rx->tone_type, &r->st.tone_type);
	const struct radio_value *tone_freq = rx_or(&rx->tone_freq, &r->st.tone_freq);
	const struct radio_value *tsql_freq = rx_or(&rx->tsql_freq, &r->st.tsql_freq);
	const struct radio_value *dtcs = rx_or(&rx->dtcs, &r->st.dtcs);
	uint8_t d[RADIO_MEM_RAW];
	size_t len;

	if (!r->have_caps)
		return RIG_ERR_NO_CAPS;
	if (idx < 0 || idx >= r->def.memories || idx >= RIG_MAX_MEMORIES)
		return RIG_ERR_RANGE;
	if (!rx->freq_valid[0] || !rx->mode[0].valid || r->def.n_memfmt == 0)
		return RIG_ERR_UNSUPPORTED;

	// The template: this channel if it holds a record, else the longest one read
	if (r->mem[idx].valid && !r->mem[idx].empty && r->mem[idx].raw_len > 0)
		tpl = &r->mem[idx];
	for (int i = 0; tpl == NULL && i < r->def.memories && i < RIG_MAX_MEMORIES; i++) {
		const struct radio_memory *m = &r->mem[i];

		if (m->valid && !m->empty && m->raw_len > 0 && (tpl == NULL || m->raw_len > tpl->raw_len))
			tpl = m;
	}
	if (tpl == NULL)
		return RIG_ERR_UNSUPPORTED;	/* nothing read to lay the record on: MW */
	len = tpl->raw_len;
	memcpy(d, tpl->raw, len);

	for (size_t f = 0; f < r->def.n_memfmt; f++) {
		const struct rig_memfield *mf = &r->def.memfmt[f];
		const size_t i = (size_t)mf->pos - 1;
		const size_t n = (size_t)mf->len;
		uint8_t fq[6];

		if (i + n > len)
			continue;
		switch (mf->spec) {
		case 'f':
			{	/* BCD, least significant first, as long as the field (IC-905: 6) */
				uint64_t hz = rx->freq_hz[0];

				for (size_t k = 0; k < n && k < sizeof(fq); k++) {
					fq[k] = (uint8_t)(hz % 10u);
					hz /= 10u;
					fq[k] = (uint8_t)(fq[k] | (hz % 10u) << 4);
					hz /= 10u;
				}
				if (n <= sizeof(fq))
					memcpy(d + i, fq, n);
			}
			break;
		case 'g':
			d[i] = bcd_encode_char(rx->mode[0].reg);
			break;
		case 'h':
			if (rx->mode[0].filter >= 1)
				d[i] = bcd_encode_char(rx->mode[0].filter);
			break;
		case 'i':
			d[i] = bcd_encode_char(rx->mode[0].data);
			break;
		case 'k':	/* HF: data high, tone mode low */
			d[i] = (uint8_t)(((rx->mode[0].data & 0x0f) << 4) |
				(tone_type->valid ? tone_type->value & 0x0f : d[i] & 0x0f));
			break;
		case 'j': {	/* VHF / UHF: duplex high (0 simplex, 1 DUP-, 2 DUP+), tone mode low */
			int dup = (d[i] >> 4) & 0x0f;

			if (r->st.tx_split.valid)
				dup = r->st.tx_split.value == 0x11 ? 1 : r->st.tx_split.value == 0x12 ? 2 : 0;
			d[i] = (uint8_t)((dup << 4) | (tone_type->valid ? tone_type->value & 0x0f : d[i] & 0x0f));
			break;
		}
		case 'n':
		case 'o': {	/* 0, hundreds and tens, units and tenths */
			const struct radio_value *v = mf->spec == 'n' ? tone_freq : tsql_freq;

			if (n == 3 && v->valid && v->value > 0) {
				d[i] = 0x00;
				d[i + 1] = bcd_encode_char(v->value / 100);
				d[i + 2] = bcd_encode_char(v->value % 100);
			}
			break;
		}
		case 'p':	/* DTCS polarity */
			if (dtcs->valid)
				d[i] = bcd_encode_char(dtcs->value / 1000);
			break;
		case 'q':	/* DTCS code, 2 bytes BCD */
			if (n == 2 && dtcs->valid) {
				d[i] = bcd_encode_char(dtcs->value % 1000 / 100);
				d[i + 1] = bcd_encode_char(dtcs->value % 100);
			}
			break;
		case 's':	/* the duplex offset, as 0C: 100 Hz digit first */
			if (n == 3 && r->st.dup_offset.valid) {
				const int u = r->st.dup_offset.value / 100;

				d[i] = bcd_encode_char(u % 100);
				d[i + 1] = bcd_encode_char(u / 100 % 100);
				d[i + 2] = bcd_encode_char(u / 10000 % 100);
			}
			break;
		case 't':
		case 'u':
		case 'v':	/* UR, R1, R2 as the rig transmits with them */
			if (n == 8 && r->st.dv.tx_valid) {
				const char *s = mf->spec == 't' ? r->st.dv.ur : mf->spec == 'u' ? r->st.dv.r1 : r->st.dv.r2;
				char target[DV_FIELD + 1];
				size_t k;

				// UR a repeater command (unlink, info, echo, a reflector link): CQCQCQ, so
				// the channel calls CQ, not the command each time it is used (2026-12-12)
				if (mf->spec == 't') {
					const enum dv_route kind = dv_route_of(r->st.dv.ur, r->st.dv.r2, target);

					if (kind == DV_UNLINK || kind == DV_INFO || kind == DV_ECHO || kind == DV_LINK)
						s = "CQCQCQ  ";
				}

				for (k = 0; k < 8; k++)
					d[i + k] = s[k] != '\0' ? (uint8_t)s[k] : ' ';
			}
			break;
		case 'z':	/* the name: the channel's own, else none */
			if (tpl != &r->mem[idx])
				memset(d + i, ' ', n);
			break;
		default:
			break;
		}
	}
	return rig_write_memory_raw(r, channel, d, len);
}

//
// Addition 82: a receiver busy for an RX lamp (rig.h)
//

bool rig_rx_busy(const struct radio_state *st)
{
	bool known = st->sql_open.valid;
	bool open = st->sql_open.valid && st->sql_open.value != 0;

	const int n = st->receivers > 0 ? st->receivers : 1;	/* not reported yet: rx[0] all the same */

	for (int i = 0; i < n && i < RADIO_MAX_RX; i++) {
		const struct radio_value *v = &st->rx[i].sql_open;

		known = known || v->valid;
		open = open || (v->valid && v->value != 0);
	}
	return open || !known;
}
