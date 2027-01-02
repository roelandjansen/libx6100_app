// SPDX-License-Identifier: GPL-3.0-only
//
// One Yaesu System Fusion frame. See ysf_frame.h, also for where this comes from.
//

#include "core/ysf_frame.h"

#include <math.h>
#include <string.h>

#define C_CONV_MAX	180		/* symbols (bits before coding) at most */
#define C_STATES	16
#define C_PN_BITS	512
#define C_CSD_BYTES	20

// D4 71 C9 63 4D
const int8_t ysf_sync[YSF_SYNC_SYMS] = { -3, 3, 3, 1, 3, -3, 1, 3, -3, 1, -1, 3, 3, -1, 3, -3, 3, 1, -3, 3 };

//
// Small codes: CRC, whitening, Golay, Hamming
//

// CCITT, from 0, inverted
uint16_t ysf_crc16(const uint8_t *p, int n)
{
	uint32_t crc = 0;

	for (int i = 0; i < n; i++) {
		crc ^= (uint32_t)p[i] << 8;
		for (int b = 0; b < 8; b++)
			crc = (crc & 0x8000u) != 0 ? (crc << 1) ^ 0x1021u : crc << 1;
	}
	return (uint16_t)(~crc & 0xffffu);
}

bool ysf_pn(int i)
{
	static uint8_t G_PN[C_PN_BITS];
	static bool G_MADE;

	if (!G_MADE) {
		uint32_t sr = 0x1c9;

		for (int k = 0; k < C_PN_BITS; k++) {
			G_PN[k] = (uint8_t)(sr & 1u);
			sr = (sr >> 1) | ((((sr >> 4) ^ sr) & 1u) << 8);
		}
		G_MADE = true;
	}
	return G_PN[i & (C_PN_BITS - 1)] != 0;
}

// The 11 parity bits of 12 data bits: Golay (23,12), generator C75
static uint32_t golay_parity(uint32_t data12)
{
	uint32_t v = data12 << 11;

	for (int i = 22; i >= 11; i--)
		if ((v & (1u << i)) != 0)
			v ^= 0xC75u << (i - 11);
	return v & 0x7ffu;
}

static int ones(uint32_t v)
{
	int n = 0;

	for (; v != 0; v &= v - 1)
		n++;
	return n;
}

uint32_t ysf_golay24(uint16_t data12)
{
	const uint32_t w = ((uint32_t)data12 << 11) | golay_parity(data12);

	return (w << 1) | (uint32_t)(ones(w) & 1);
}

// 23 bits (data first) to their 12 data bits, up to three wrong ones corrected; errs counted up
static uint32_t golay23(uint32_t word, int *errs)
{
	static uint32_t G_FIX[2048];		/* the wrong bits of each syndrome */
	static bool G_MADE;
	uint32_t fix;

	if (!G_MADE) {
		for (int a = 0; a < 23; a++)
			for (int b = a; b < 23; b++)
				for (int c = b; c < 23; c++) {
					const uint32_t e = (1u << a) | (1u << b) | (1u << c);

					G_FIX[golay_parity(e >> 11) ^ (e & 0x7ffu)] = e;
				}
		G_MADE = true;
	}
	fix = G_FIX[golay_parity(word >> 11) ^ (word & 0x7ffu)];
	*errs += ones(fix);
	return (word ^ fix) >> 11;
}

// 15 bits (data first) to their 11 data bits, one wrong one corrected
static uint32_t hamming15(uint32_t word, int *errs)
{
	static const uint32_t C_CHECK[4] = { 0x7f08, 0x78e4, 0x66d2, 0x55b1 };
	uint32_t syn = 0;

	for (int i = 0; i < 4; i++)
		syn = (syn << 1) | (uint32_t)(ones(word & C_CHECK[i]) & 1);
	if (syn != 0)
		for (int b = 0; b < 15; b++) {
			uint32_t s = 0;

			for (int i = 0; i < 4; i++)
				s = (s << 1) | ((C_CHECK[i] >> b) & 1u);
			if (s == syn) {
				word ^= 1u << b;
				(*errs)++;
				break;
			}
		}
	return word >> 4;
}

//
// Symbols to bits: +3 01, +1 00, -1 10, -3 11. Soft: below 0 a one, by how much how sure
//

static float soft_hi(float s)
{
	return s;
}

static float soft_lo(float s)
{
	return 2.0f - fabsf(s);
}

static uint8_t hard(float soft)
{
	return soft < 0.0f ? 1 : 0;
}

//
// The convolutional code: rate 1/2, 16 states (G1 1+D3+D4, G2 1+D+D2+D4), soft Viterbi
//

static uint8_t conv_out(unsigned int state, unsigned int bit)
{
	// state: the last four bits, the latest lowest
	const unsigned int d1 = state & 1u;
	const unsigned int d2 = (state >> 1) & 1u;
	const unsigned int d3 = (state >> 2) & 1u;
	const unsigned int d4 = (state >> 3) & 1u;

	return (uint8_t)((((bit + d3 + d4) & 1u) << 1) | ((bit + d1 + d2 + d4) & 1u));
}

// sym in the order sent before interleaving. The bits out; returns how many of the received
// ones the decoder had to change
static int conv_decode(const float *sym, int n, uint8_t *out)
{
	static uint8_t G_FROM[C_CONV_MAX][C_STATES];
	float cost[C_STATES];
	float next[C_STATES];
	unsigned int state = 0;
	unsigned int best = 0;
	int errs = 0;

	for (int s = 0; s < C_STATES; s++)
		cost[s] = s == 0 ? 0.0f : 1e6f;
	for (int i = 0; i < n; i++) {
		const float hi = fmaxf(-2.0f, fminf(2.0f, soft_hi(sym[i])));
		const float lo = soft_lo(sym[i]);

		for (unsigned int s = 0; s < C_STATES; s++)
			next[s] = 1e9f;
		for (unsigned int s = 0; s < C_STATES; s++)
			for (unsigned int b = 0; b < 2; b++) {
				const uint8_t o = conv_out(s, b);
				const unsigned int to = ((s << 1) | b) & (C_STATES - 1);
				const float c = cost[s] + ((o & 2u) != 0 ? hi : -hi) + ((o & 1u) != 0 ? lo : -lo);

				if (c < next[to]) {
					next[to] = c;
					G_FROM[i][to] = (uint8_t)s;
				}
			}
		memcpy(cost, next, sizeof(cost));
	}
	for (unsigned int s = 1; s < C_STATES; s++)
		if (cost[s] < cost[best])
			best = s;
	state = best;
	for (int i = n - 1; i >= 0; i--) {
		const unsigned int from = G_FROM[i][state];
		const uint8_t o = conv_out(from, state & 1u);

		out[i] = (uint8_t)(state & 1u);
		errs += (o >> 1) != hard(soft_hi(sym[i]));
		errs += (o & 1u) != hard(soft_lo(sym[i]));
		state = from;
	}
	return errs;
}

static void pack(const uint8_t *bit, int bytes, uint8_t *out)
{
	for (int i = 0; i < bytes; i++) {
		out[i] = 0;
		for (int b = 0; b < 8; b++)
			out[i] = (uint8_t)((out[i] << 1) | bit[8 * i + b]);
	}
}

//
// Interleaving
//

int ysf_fich_pos(int sym)
{
	return (sym % 20) * 5 + sym / 20;
}

int ysf_dch_pos(int sym)
{
	return (sym % 20) * 9 + sym / 20;
}

//
// The FICH
//

static bool fich_decode(const float *sym, struct ysf_fich *f, int *errs)
{
	float in[YSF_FICH_SYMS];
	uint8_t bit[YSF_FICH_SYMS];
	uint8_t data[48];
	uint8_t b[6];
	int fixed = 0;

	for (int i = 0; i < YSF_FICH_SYMS; i++)
		in[ysf_fich_pos(i)] = sym[i];
	*errs = conv_decode(in, YSF_FICH_SYMS, bit);
	for (int w = 0; w < 4; w++) {
		uint32_t word = 0;

		for (int i = 0; i < 23; i++)
			word = (word << 1) | bit[24 * w + i];
		word = golay23(word, &fixed);
		for (int i = 0; i < 12; i++)
			data[12 * w + i] = (uint8_t)((word >> (11 - i)) & 1u);
	}
	pack(data, 6, b);
	if (ysf_crc16(b, 4) != (uint16_t)((b[4] << 8) | b[5]))
		return false;
	f->fi = b[0] >> 6;
	f->cm = (b[0] >> 2) & 3;
	f->bn = b[0] & 3;
	f->bt = b[1] >> 6;
	f->fn = (b[1] >> 3) & 7;
	f->ft = b[1] & 7;
	f->voip = (b[2] & 4) != 0;
	f->dt = b[2] & 3;
	f->dgid = b[3] & 0x7f;
	return true;
}

int ysf_fich_errs(const float sym[YSF_FRAME_SYMS])
{
	struct ysf_fich f;
	int errs = 0;

	return fich_decode(sym + YSF_SYNC_SYMS, &f, &errs) ? errs : -1;
}

//
// Data channels: bytes, whitened, with a CRC
//

static bool dch_decode(const float *in, int syms, int bytes, uint8_t *out)
{
	uint8_t bit[C_CONV_MAX];
	uint8_t b[C_CSD_BYTES + 2];

	conv_decode(in, syms, bit);
	pack(bit, bytes + 2, b);
	if (ysf_crc16(b, bytes) != (uint16_t)((b[bytes] << 8) | b[bytes + 1]))
		return false;
	for (int i = 0; i < bytes; i++) {
		uint8_t pn = 0;

		for (int k = 0; k < 8; k++)
			pn = (uint8_t)((pn << 1) | (ysf_pn(8 * i + k) ? 1 : 0));
		out[i] = b[i] ^ pn;
	}
	return true;
}

// Ten characters as a call sign: printable, the spaces after it off
static bool call_text(const uint8_t *in, char *out)
{
	int n = 0;

	for (int i = 0; i < YSF_CALL_MAX - 1; i++) {
		out[i] = in[i] >= ' ' && in[i] < 0x7f ? (char)in[i] : ' ';
		if (out[i] != ' ')
			n = i + 1;
	}
	out[n] = '\0';
	return n > 0;
}

static void csd1(struct ysf_frame_rx *r, const uint8_t *b, struct ysf_frame *out)
{
	if (r->fich.cm == 1)
		return;			/* radio IDs, no call signs */
	call_text(b, r->dst);
	out->src_new = call_text(b + 10, r->src);
}

static void csd2(struct ysf_frame_rx *r, const uint8_t *b)
{
	call_text(b, r->down);
	call_text(b + 10, r->up);
}

// Header and terminator: both call sign blocks, in turns of 36 symbols
static void header(struct ysf_frame_rx *r, const float *pay, struct ysf_frame *out)
{
	float in[2][C_CONV_MAX];
	uint8_t b[C_CSD_BYTES];

	for (int i = 0; i < 360; i++) {
		const int turn = i / 36;

		in[turn & 1][ysf_dch_pos((turn / 2) * 36 + i % 36)] = pay[i];
	}
	if (dch_decode(in[0], C_CONV_MAX, C_CSD_BYTES, b))
		csd1(r, b, out);
	if (dch_decode(in[1], C_CONV_MAX, C_CSD_BYTES, b))
		csd2(r, b);
}

//
// Voice
//

// V/D mode 2: 104 bits, 26 columns of 4, whitened; the first 81 are 27 bits sent three times,
// then 22 once and a 0
static void voice_vd2(const float *sym, struct ysf_voice *v)
{
	float soft[104];

	for (int i = 0; i < 104; i++) {
		const int at = (i % 4) * 26 + i / 4;
		const float s = (i & 1) == 0 ? soft_hi(sym[i / 2]) : soft_lo(sym[i / 2]);

		soft[at] = ysf_pn(at) ? -s : s;
	}
	v->kind = YSF_VOICE_AMBE49;
	v->errs = 0;
	for (int i = 0; i < 27; i++) {
		const float s = soft[3 * i] + soft[3 * i + 1] + soft[3 * i + 2];

		v->bit[i] = hard(s);
		for (int k = 0; k < 3; k++)
			v->errs += hard(soft[3 * i + k]) != v->bit[i];
	}
	for (int i = 0; i < 22; i++)
		v->bit[27 + i] = hard(soft[81 + i]);
}

// V/D mode 1: 72 bits as sent; the vocoder library has their interleaving's inverse and FEC
static void voice_vd1(const float *sym, struct ysf_voice *v)
{
	v->kind = YSF_VOICE_AMBE72;
	v->errs = 0;
	for (int i = 0; i < 36; i++) {
		v->bit[2 * i] = hard(soft_hi(sym[i]));
		v->bit[2 * i + 1] = hard(soft_lo(sym[i]));
	}
}

// VW: 144 bits: four Golay words, three Hamming words, 7 bits; all after the first scrambled
// with a sequence the first one's data starts
static void voice_vw(const float *sym, struct ysf_voice *v)
{
	// In groups of 12 bits: columns of six, the two halves with rows swapped
	static const uint8_t C_COL[12] = { 0, 24, 48, 72, 96, 120, 25, 1, 73, 49, 121, 97 };
	uint8_t raw[144];
	uint32_t word = 0;
	uint32_t u;
	uint32_t pn;
	int at = 0;

	v->kind = YSF_VOICE_IMBE88;
	v->errs = 0;
	for (int i = 0; i < 144; i++)
		raw[C_COL[i % 12] + 2 * (i / 12)] = hard((i & 1) == 0 ? soft_hi(sym[i / 2]) : soft_lo(sym[i / 2]));

	for (int i = 0; i < 23; i++)
		word = (word << 1) | raw[i];
	u = golay23(word, &v->errs);
	pn = u << 4;
	for (int i = 23; i < 137; i++) {
		pn = (pn * 173u + 13849u) & 0xffffu;
		raw[i] ^= (uint8_t)(pn >> 15);
	}
	for (int k = 0; k < 7; k++) {
		const int from = k < 4 ? 23 * k : 92 + 15 * (k - 4);
		const int len = k < 4 ? 23 : 15;
		const int data = k < 4 ? 12 : 11;

		if (k > 0) {
			word = 0;
			for (int i = 0; i < len; i++)
				word = (word << 1) | raw[from + i];
			u = k < 4 ? golay23(word, &v->errs) : hamming15(word, &v->errs);
		}
		for (int i = data - 1; i >= 0; i--)
			v->bit[at++] = (uint8_t)((u >> i) & 1u);
	}
	for (int i = 137; i < 144; i++)
		v->bit[at++] = raw[i];
}

//
// The three kinds of communication frame
//

static void comm_vd2(struct ysf_frame_rx *r, const float *pay, struct ysf_frame *out)
{
	float in[YSF_FICH_SYMS];
	uint8_t b[10];

	for (int k = 0; k < 5; k++) {
		for (int i = 0; i < 20; i++)
			in[ysf_fich_pos(20 * k + i)] = pay[72 * k + i];
		voice_vd2(pay + 72 * k + 20, &out->voice[k]);
	}
	out->voice_n = 5;
	if (!dch_decode(in, YSF_FICH_SYMS, 10, b) || r->fich.cm == 1)
		return;
	switch (r->fich.fn) {
	case 0: call_text(b, r->dst); break;
	case 1: out->src_new = call_text(b, r->src); break;
	case 2: call_text(b, r->down); break;
	case 3: call_text(b, r->up); break;
	default: break;			/* remarks, GPS */
	}
}

static void comm_vd1(struct ysf_frame_rx *r, const float *pay, struct ysf_frame *out)
{
	float in[C_CONV_MAX];
	uint8_t b[C_CSD_BYTES];

	for (int k = 0; k < 5; k++) {
		for (int i = 0; i < 36; i++)
			in[ysf_dch_pos(36 * k + i)] = pay[72 * k + i];
		voice_vd1(pay + 72 * k + 36, &out->voice[k]);
	}
	out->voice_n = 5;
	if (!dch_decode(in, C_CONV_MAX, C_CSD_BYTES, b))
		return;
	if (r->fich.fn == 0)
		csd1(r, b, out);
	else if (r->fich.fn == 1)
		csd2(r, b);
}

static void comm_vw(struct ysf_frame_rx *r, const float *pay, struct ysf_frame *out)
{
	// The frame after the header: remarks (not used here), then two voice frames
	const int first = r->sub_header ? 3 : 0;

	for (int k = first; k < 5; k++)
		voice_vw(pay + 72 * k, &out->voice[out->voice_n++]);
}

//
// Public
//

void ysf_frame_reset(struct ysf_frame_rx *r)
{
	memset(r, 0, sizeof(*r));
}

bool ysf_frame_decode(struct ysf_frame_rx *r, const float sym[YSF_FRAME_SYMS], struct ysf_frame *out)
{
	const float *pay = sym + YSF_SYNC_SYMS + YSF_FICH_SYMS;

	memset(out, 0, sizeof(*out));
	out->fich_ok = fich_decode(sym + YSF_SYNC_SYMS, &out->fich, &out->fich_errs);
	if (out->fich_ok) {
		r->fich = out->fich;
		r->have = true;
	} else {
		// A frame in the middle of an over: as the one before, the next frame number
		if (!r->have)
			return false;
		if (r->fich.fi == YSF_FI_HEADER) {
			r->fich.fi = YSF_FI_COMM;
			r->fich.fn = 0;
		} else if (r->fich.fi == YSF_FI_COMM) {
			r->fich.fn = r->fich.fn >= r->fich.ft ? 0 : (uint8_t)(r->fich.fn + 1);
		} else {
			return false;
		}
		out->fich = r->fich;
	}

	switch (r->fich.fi) {
	case YSF_FI_HEADER:
	case YSF_FI_TERM:
		header(r, pay, out);
		r->sub_header = r->fich.fi == YSF_FI_HEADER;
		break;
	case YSF_FI_COMM:
		if (r->fich.dt == YSF_DT_VD2)
			comm_vd2(r, pay, out);
		else if (r->fich.dt == YSF_DT_VD1)
			comm_vd1(r, pay, out);
		else if (r->fich.dt == YSF_DT_VW)
			comm_vw(r, pay, out);
		r->sub_header = false;
		break;
	default:
		break;
	}
	return true;
}

const char *ysf_mode_name(const struct ysf_fich *f)
{
	static const char *const C_NAMES[4] = { "V/D1", "DATA", "DN", "VW" };

	return C_NAMES[f->dt & 3];
}
