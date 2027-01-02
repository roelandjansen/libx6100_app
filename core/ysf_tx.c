// SPDX-License-Identifier: GPL-3.0-only
//
// Yaesu System Fusion frames and a test signal made. See ysf_tx.h.
//

#include "core/ysf_tx.h"

#include <math.h>
#include <string.h>

#include "core/c4fm_voc.h"

#define C_BAUD		4800.0
#define C_ROLLOFF	0.2
#define C_PI		3.14159265358979323846
#define C_DCH_BYTES	22		/* 20 and the CRC */
#define C_DCH_SYMS	180
#define C_DEEMPH_S	530e-6		/* 300 Hz, as for speech on FM */

//
// Codes
//

static int8_t level_of(int hi, int lo)
{
	return (int8_t)(hi == 0 ? (lo == 0 ? 1 : 3) : (lo == 0 ? -1 : -3));
}

// The convolutional code (rate 1/2, 16 states), a symbol a bit
static void conv(const uint8_t *bit, int n, int8_t *sym)
{
	int d1 = 0;
	int d2 = 0;
	int d3 = 0;
	int d4 = 0;

	for (int i = 0; i < n; i++) {
		const int d = bit[i];

		sym[i] = level_of((d + d3 + d4) & 1, (d + d1 + d2 + d4) & 1);
		d4 = d3;
		d3 = d2;
		d2 = d1;
		d1 = d;
	}
}

// Ten characters of a call sign, filled up with spaces
static void pad10(char *out, const char *in)
{
	for (int i = 0; i < YSF_CALL_MAX - 1; i++) {
		out[i] = *in != '\0' ? *in : ' ';
		if (*in != '\0')
			in++;
	}
}

// A data channel: whitened, a CRC, coded; syms more than its bits: zeros behind them
static void dch(const char *text, int bytes, int syms, int8_t *sym)
{
	uint8_t b[C_DCH_BYTES];
	uint8_t bit[C_DCH_SYMS] = { 0 };
	uint16_t crc;

	for (int i = 0; i < bytes; i++) {
		b[i] = (uint8_t)text[i];
		for (int k = 0; k < 8; k++)
			b[i] ^= (uint8_t)((ysf_pn(8 * i + k) ? 1 : 0) << (7 - k));
	}
	crc = ysf_crc16(b, bytes);
	b[bytes] = (uint8_t)(crc >> 8);
	b[bytes + 1] = (uint8_t)crc;
	for (int i = 0; i < (bytes + 2) * 8; i++)
		bit[i] = (b[i / 8] >> (7 - i % 8)) & 1;
	conv(bit, syms, sym);
}

//
// Frames
//

void ysf_tx_fich(int8_t sym[YSF_FRAME_SYMS], const struct ysf_fich *f)
{
	uint8_t b[6] = { 0 };
	uint8_t bit[YSF_FICH_SYMS] = { 0 };
	int8_t s[YSF_FICH_SYMS];
	uint16_t crc;

	b[0] = (uint8_t)((f->fi << 6) | (2 << 4) | (f->cm << 2) | f->bn);
	b[1] = (uint8_t)((f->bt << 6) | (f->fn << 3) | f->ft);
	b[2] = (uint8_t)((f->voip ? 4 : 0) | f->dt);
	b[3] = f->dgid;
	crc = ysf_crc16(b, 4);
	b[4] = (uint8_t)(crc >> 8);
	b[5] = (uint8_t)crc;
	for (int w = 0; w < 4; w++) {
		const int at = w * 12 / 8;
		const uint32_t v = w % 2 == 0 ? ((uint32_t)b[at] << 4) | (b[at + 1] >> 4) :
			((uint32_t)(b[at] & 15) << 8) | b[at + 1];
		const uint32_t g = ysf_golay24((uint16_t)v);

		for (int i = 0; i < 24; i++)
			bit[24 * w + i] = (g >> (23 - i)) & 1;
	}
	conv(bit, YSF_FICH_SYMS, s);
	memcpy(sym, ysf_sync, YSF_SYNC_SYMS);
	for (int i = 0; i < YSF_FICH_SYMS; i++)
		sym[YSF_SYNC_SYMS + i] = s[ysf_fich_pos(i)];
}

void ysf_tx_header(int8_t sym[YSF_FRAME_SYMS], const char *dst, const char *src, const char *down, const char *up)
{
	int8_t *const pay = sym + YSF_SYNC_SYMS + YSF_FICH_SYMS;
	char text[20];
	int8_t s[2][C_DCH_SYMS];

	pad10(text, dst);
	pad10(text + 10, src);
	dch(text, 20, C_DCH_SYMS, s[0]);
	pad10(text, down);
	pad10(text + 10, up);
	dch(text, 20, C_DCH_SYMS, s[1]);
	for (int i = 0; i < 360; i++) {
		const int turn = i / 36;

		pay[i] = s[turn & 1][ysf_dch_pos((turn / 2) * 36 + i % 36)];
	}
}

void ysf_tx_vd2(int8_t sym[YSF_FRAME_SYMS], const char *text, const uint8_t voice[YSF_VOICE_MAX][49])
{
	int8_t *const pay = sym + YSF_SYNC_SYMS + YSF_FICH_SYMS;
	char t[10];
	int8_t d[YSF_FICH_SYMS];

	pad10(t, text);
	dch(t, 10, YSF_FICH_SYMS, d);
	for (int k = 0; k < YSF_VOICE_MAX; k++) {
		uint8_t bit[104] = { 0 };
		uint8_t out[104];

		for (int i = 0; i < 20; i++)
			pay[72 * k + i] = d[ysf_fich_pos(20 * k + i)];
		for (int i = 0; i < 27; i++)
			bit[3 * i] = bit[3 * i + 1] = bit[3 * i + 2] = voice[k][i];
		for (int i = 0; i < 22; i++)
			bit[81 + i] = voice[k][27 + i];
		for (int i = 0; i < 104; i++) {
			const int at = (i % 4) * 26 + i / 4;

			out[i] = bit[at] ^ (ysf_pn(at) ? 1 : 0);
		}
		for (int i = 0; i < 52; i++)
			pay[72 * k + 20 + i] = level_of(out[2 * i], out[2 * i + 1]);
	}
}

//
// An over as audio
//

static double rrc_at(double t)		/* t in symbols */
{
	const double b = C_ROLLOFF;

	if (fabs(t) < 1e-9)
		return 1.0 - b + 4.0 * b / C_PI;
	if (fabs(fabs(4.0 * b * t) - 1.0) < 1e-9)
		return b / sqrt(2.0) * ((1.0 + 2.0 / C_PI) * sin(C_PI / (4.0 * b)) + (1.0 - 2.0 / C_PI) * cos(C_PI / (4.0 * b)));
	return (sin(C_PI * t * (1.0 - b)) + 4.0 * b * t * cos(C_PI * t * (1.0 + b))) /
		(C_PI * t * (1.0 - 16.0 * b * b * t * t));
}

static void make_frame(struct ysf_tx *t)
{
	// As a recorded repeater does in DN: frame total 7; the call signs in turn, then
	// what would be remarks and a position, empty here
	static const char C_ALL[] = "**********";
	struct ysf_fich f = { .ft = 7, .dt = YSF_DT_VD2 };
	uint8_t voice[YSF_VOICE_MAX][49];

	if (t->frame > 0 && t->opt.voice != NULL)
		t->last = !t->opt.voice(t->opt.ud, voice);
	else if (t->frame > t->opt.frames)
		t->last = true;
	else
		for (int k = 0; k < YSF_VOICE_MAX; k++)
			c4fm_voc_silence(voice[k]);
	f.fi = t->frame == 0 ? YSF_FI_HEADER : t->last ? YSF_FI_TERM : YSF_FI_COMM;
	f.fn = f.fi == YSF_FI_COMM ? (uint8_t)((t->frame - 1) & 7) : 0;
	ysf_tx_fich(t->sym, &f);
	if (f.fi != YSF_FI_COMM) {
		ysf_tx_header(t->sym, C_ALL, t->opt.call, "", "");
		return;
	}
	ysf_tx_vd2(t->sym, f.fn == 0 ? C_ALL : f.fn == 1 ? t->opt.call : "", voice);
}

// The next symbol of all of it
static float next_symbol(struct ysf_tx *t)
{
	if (t->run_in > 0) {
		const int k = t->run_in-- & 3;

		return k == 0 || k == 3 ? 3.0f : -3.0f;	/* 1200 Hz */
	}
	if (t->over) {
		if (t->tail > 0)
			t->tail--;
		else
			atomic_store_explicit(&t->done, true, memory_order_release);
		return 0.0f;
	}
	if (t->at == 0)
		make_frame(t);
	{
		const float s = (float)t->sym[t->at];

		if (++t->at == YSF_FRAME_SYMS) {
			t->at = 0;
			t->frame++;
			t->over = t->last;
		}
		return s;
	}
}

void ysf_tx_start(struct ysf_tx *t, const struct ysf_tx_opt *opt)
{
	const int db = opt->level_db > YSF_TX_LEVEL_MAX ? YSF_TX_LEVEL_MAX : opt->level_db;

	memset(t, 0, sizeof(*t));
	t->opt = *opt;
	t->opt.call[YSF_CALL_MAX - 1] = '\0';
	t->gain = powf(10.0f, (float)db / 20.0f) / 3.0f * (opt->invert ? -1.0f : 1.0f);
	for (int i = 0; i <= 2 * YSF_TX_SPAN * YSF_TX_STEPS; i++)
		t->taps[i] = (float)rrc_at((double)i / YSF_TX_STEPS - YSF_TX_SPAN);
	t->run_in = YSF_TX_RUN_IN;
	t->tail = 2 * YSF_TX_SPAN + 1;
	t->phase = 1.0;
	atomic_init(&t->done, false);
}

void ysf_tx_fill(struct ysf_tx *t, float *out, size_t n, uint32_t rate)
{
	const double step = C_BAUD / (double)rate;
	const double a = exp(-1.0 / (C_DEEMPH_S * (double)rate));

	for (size_t i = 0; i < n; i++) {
		float x = 0.0f;

		while (t->phase >= 1.0) {
			t->phase -= 1.0;
			memmove(t->past, t->past + 1, sizeof(t->past) - sizeof(t->past[0]));
			t->past[2 * YSF_TX_SPAN] = next_symbol(t);
		}
		// past[k] was sent (2 * SPAN - k + phase) symbols ago, its middle SPAN after that
		for (int k = 1; k <= 2 * YSF_TX_SPAN; k++) {
			const double at = ((double)(2 * YSF_TX_SPAN - k) + t->phase) * YSF_TX_STEPS;
			const int j = (int)at;
			const float f = (float)(at - j);

			x += t->past[k] * (t->taps[j] + f * (t->taps[j + 1] - t->taps[j]));
		}
		x *= t->gain;
		if (t->opt.deemph) {
			t->de = (float)a * t->de + (float)(1.0 - a) * x;
			x = t->de;
		}
		out[i] = x;
		t->phase += step;
	}
}

bool ysf_tx_done(const struct ysf_tx *t)
{
	return atomic_load_explicit(&t->done, memory_order_acquire);
}
