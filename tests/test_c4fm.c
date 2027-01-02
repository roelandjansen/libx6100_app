// SPDX-License-Identifier: GPL-3.0-or-later
//
// Host test (addition 96): C4FM receive on frames made here: every kind of frame back from its
// symbols, and whole overs as audio, flat, through a receiver's speech filter and as the
// 12 kHz IF, with the host's calls and the heard list
//

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/c4fm.h"
#include "core/ysf_demod.h"
#include "core/ysf_frame.h"

static int G_FAILS;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
		G_FAILS++; \
	} \
} while (0)

#define C_PI		3.14159265358979323846
#define C_OVER_FRAMES	20
#define C_MAX		((C_OVER_FRAMES + 8) * YSF_FRAME_SYMS * YSF_SPS)

// A small deterministic noise source
static uint32_t G_SEED = 4711u;

static uint32_t rnd(void)
{
	G_SEED = G_SEED * 1664525u + 1013904223u;
	return G_SEED >> 8;
}

static float noise(void)
{
	return ((float)rnd() / 16777216.0f - 0.5f) * 2.0f;
}

//
// A frame's encoder
//

static int8_t level_of(int hi, int lo)
{
	return (int8_t)(hi == 0 ? (lo == 0 ? 1 : 3) : (lo == 0 ? -1 : -3));
}

// Bits through the convolutional code; n symbols out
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

static void unpack(const uint8_t *b, int bytes, uint8_t *bit)
{
	for (int i = 0; i < bytes * 8; i++)
		bit[i] = (b[i / 8] >> (7 - i % 8)) & 1;
}

static void put_fich(int8_t *frame, const struct ysf_fich *f)
{
	uint8_t b[6] = { 0 };
	uint8_t bit[YSF_FICH_SYMS] = { 0 };
	int8_t sym[YSF_FICH_SYMS];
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
	conv(bit, YSF_FICH_SYMS, sym);
	for (int i = 0; i < YSF_SYNC_SYMS; i++)
		frame[i] = ysf_sync[i];
	for (int i = 0; i < YSF_FICH_SYMS; i++)
		frame[YSF_SYNC_SYMS + i] = sym[ysf_fich_pos(i)];
}

static void dch(const char *text, int bytes, int syms, int8_t *sym)
{
	uint8_t b[22];
	uint8_t bit[180] = { 0 };
	uint16_t crc;

	for (int i = 0; i < bytes; i++) {
		b[i] = (uint8_t)text[i];
		for (int k = 0; k < 8; k++)
			b[i] ^= (uint8_t)((ysf_pn(8 * i + k) ? 1 : 0) << (7 - k));
	}
	crc = ysf_crc16(b, bytes);
	b[bytes] = (uint8_t)(crc >> 8);
	b[bytes + 1] = (uint8_t)crc;
	unpack(b, bytes + 2, bit);
	conv(bit, syms, sym);
}

static void put_header(int8_t *frame, const char *to_from, const char *down_up)
{
	int8_t a[180];
	int8_t b[180];

	dch(to_from, 20, 180, a);
	dch(down_up, 20, 180, b);
	for (int i = 0; i < 360; i++) {
		const int turn = i / 36;
		const int at = ysf_dch_pos((turn / 2) * 36 + i % 36);

		frame[120 + i] = (turn & 1) == 0 ? a[at] : b[at];
	}
}

static void put_vd2(int8_t *frame, const char *call, uint8_t voice[5][49])
{
	int8_t d[100];

	dch(call, 10, 100, d);
	for (int k = 0; k < 5; k++) {
		uint8_t bit[104] = { 0 };
		uint8_t out[104];

		for (int i = 0; i < 20; i++)
			frame[120 + 72 * k + i] = d[ysf_fich_pos(20 * k + i)];
		for (int i = 0; i < 27; i++)
			bit[3 * i] = bit[3 * i + 1] = bit[3 * i + 2] = voice[k][i];
		for (int i = 0; i < 22; i++)
			bit[81 + i] = voice[k][27 + i];
		for (int i = 0; i < 104; i++) {
			const int at = (i % 4) * 26 + i / 4;

			out[i] = bit[at] ^ (ysf_pn(at) ? 1 : 0);
		}
		for (int i = 0; i < 52; i++)
			frame[140 + 72 * k + i] = level_of(out[2 * i], out[2 * i + 1]);
	}
}

// The parity of 11 data bits, IMBE's Hamming (15,11)
static uint32_t ham15(uint32_t data)
{
	static const uint32_t C_CHECK[4] = { 0x7f08, 0x78e4, 0x66d2, 0x55b1 };

	for (uint32_t p = 0; p < 16; p++) {
		const uint32_t w = (data << 4) | p;
		bool ok = true;

		for (int i = 0; i < 4; i++) {
			uint32_t v = w & C_CHECK[i];
			int n = 0;

			for (; v != 0; v &= v - 1)
				n++;
			ok = ok && (n & 1) == 0;
		}
		if (ok)
			return w;
	}
	return 0;
}

static void put_vw(int8_t *frame, int k, const uint8_t voice[88])
{
	static const int C_COL[12] = { 0, 24, 48, 72, 96, 120, 25, 1, 73, 49, 121, 97 };
	uint8_t raw[144];
	uint32_t pn = 0;
	int at = 0;
	int n = 0;

	for (int w = 0; w < 7; w++) {
		const int data = w < 4 ? 12 : 11;
		const int len = w < 4 ? 23 : 15;
		uint32_t v = 0;
		uint32_t c;

		for (int i = 0; i < data; i++)
			v = (v << 1) | voice[at++];
		if (w == 0)
			pn = v << 4;
		c = w < 4 ? ysf_golay24((uint16_t)v) >> 1 : ham15(v);
		for (int i = len - 1; i >= 0; i--)
			raw[n++] = (c >> i) & 1;
	}
	while (n < 144)
		raw[n++] = voice[at++];
	for (int i = 23; i < 137; i++) {
		pn = (pn * 173u + 13849u) & 0xffffu;
		raw[i] ^= (uint8_t)(pn >> 15);
	}
	for (int i = 0; i < 72; i++) {
		const int a = C_COL[(2 * i) % 12] + 2 * (2 * i / 12);
		const int b = C_COL[(2 * i + 1) % 12] + 2 * ((2 * i + 1) / 12);

		frame[120 + 72 * k + i] = level_of(raw[a], raw[b]);
	}
}

//
// Frames from their symbols
//

static void soft(const int8_t *in, float *out, float n)
{
	for (int i = 0; i < YSF_FRAME_SYMS; i++)
		out[i] = (float)in[i] + n * noise();
}

static void test_frames(void)
{
	struct ysf_fich f = { .fi = YSF_FI_HEADER, .ft = 7, .dt = YSF_DT_VD2, .voip = true, .dgid = 42 };
	struct ysf_frame_rx r;
	struct ysf_frame o;
	int8_t sym[YSF_FRAME_SYMS];
	float s[YSF_FRAME_SYMS];
	uint8_t vd2[5][49];
	uint8_t vw[5][88];

	ysf_frame_reset(&r);
	put_fich(sym, &f);
	put_header(sym, "**********PA3ABC    ", "PI1XYZ    PI1XYZ-R1 ");
	soft(sym, s, 1.2f);
	CHECK(ysf_frame_decode(&r, s, &o));
	CHECK(o.fich_ok && r.fich.fi == YSF_FI_HEADER && r.fich.dgid == 42 && r.fich.voip && r.fich.ft == 7);
	CHECK(strcmp(r.src, "PA3ABC") == 0 && strcmp(r.dst, "**********") == 0);
	CHECK(strcmp(r.down, "PI1XYZ") == 0 && strcmp(r.up, "PI1XYZ-R1") == 0);

	// V/D mode 2, with wrong bits in the part sent three times
	for (int k = 0; k < 5; k++)
		for (int i = 0; i < 49; i++)
			vd2[k][i] = rnd() & 1;
	f.fi = YSF_FI_COMM;
	f.fn = 1;
	put_fich(sym, &f);
	put_vd2(sym, "PE1XXX    ", vd2);
	soft(sym, s, 0.9f);
	CHECK(ysf_frame_decode(&r, s, &o));
	CHECK(o.voice_n == 5 && o.src_new && strcmp(r.src, "PE1XXX") == 0);
	for (int k = 0; k < 5; k++)
		CHECK(o.voice[k].kind == YSF_VOICE_AMBE49 && memcmp(o.voice[k].bit, vd2[k], 49) == 0);

	// The FICH lost: taken to be the next frame
	for (int i = YSF_SYNC_SYMS; i < 120; i++)
		s[i] = 3.0f * noise();
	CHECK(ysf_frame_decode(&r, s, &o) && !o.fich_ok && r.fich.fn == 2 && o.voice_n == 5);

	// VW: five frames of 88 bits, some symbols wrong
	for (int k = 0; k < 5; k++)
		for (int i = 0; i < 88; i++)
			vw[k][i] = rnd() & 1;
	f.dt = YSF_DT_VW;
	put_fich(sym, &f);
	for (int k = 0; k < 5; k++)
		put_vw(sym, k, vw[k]);
	soft(sym, s, 0.9f);
	for (int k = 0; k < 5; k++)
		s[120 + 72 * k + 3] = -s[120 + 72 * k + 3];
	CHECK(ysf_frame_decode(&r, s, &o) && o.voice_n == 5);
	for (int k = 0; k < 5; k++)
		CHECK(o.voice[k].kind == YSF_VOICE_IMBE88 && o.voice[k].errs > 0 && memcmp(o.voice[k].bit, vw[k], 88) == 0);

	// Noise is no frame
	ysf_frame_reset(&r);
	for (int i = 0; i < YSF_FRAME_SYMS; i++)
		s[i] = 3.0f * noise();
	CHECK(!ysf_frame_decode(&r, s, &o));
}

//
// Overs as audio
//

static float G_PCM[C_MAX];

static double rrc(double t)
{
	const double b = 0.2;

	if (fabs(t) < 1e-9)
		return 1.0 - b + 4.0 * b / C_PI;
	if (fabs(fabs(4.0 * b * t) - 1.0) < 1e-9)
		return b / sqrt(2.0) * ((1.0 + 2.0 / C_PI) * sin(C_PI / (4.0 * b)) + (1.0 - 2.0 / C_PI) * cos(C_PI / (4.0 * b)));
	return (sin(C_PI * t * (1.0 - b)) + 4.0 * b * t * cos(C_PI * t * (1.0 + b))) /
		(C_PI * t * (1.0 - 16.0 * b * b * t * t));
}

enum path { PATH_FLAT, PATH_SPEECH, PATH_IF };

// Header, DN frames, terminator, noise before and after; samples made
static size_t make_over(const char *call, enum path path)
{
	static int8_t G_SYM[C_OVER_FRAMES * YSF_FRAME_SYMS];
	static float G_TAPS[8 * YSF_SPS + 1];
	char both[24];
	char text[16];
	uint8_t voice[5][49] = { { 0 } };
	const size_t lead = 2 * YSF_FRAME_SYMS * YSF_SPS;
	const size_t total = lead + sizeof(G_SYM) * YSF_SPS + lead;
	double ph = 0.0;
	double de = 0.0;
	double hp[2] = { 0.0, 0.0 };
	double was[2] = { 0.0, 0.0 };
	const double a = exp(-1.0 / (530e-6 * YSF_RATE));
	const double h = exp(-2.0 * C_PI * 200.0 / YSF_RATE);

	snprintf(both, sizeof(both), "**********%-10s", call);
	snprintf(text, sizeof(text), "%-10s", call);
	for (int k = 0; k < C_OVER_FRAMES; k++) {
		struct ysf_fich f = { .fi = k == 0 ? YSF_FI_HEADER : k == C_OVER_FRAMES - 1 ? YSF_FI_TERM : YSF_FI_COMM,
			.ft = 6, .fn = (uint8_t)(k == 0 ? 0 : (k - 1) % 7), .dt = YSF_DT_VD2 };
		int8_t *at = &G_SYM[k * YSF_FRAME_SYMS];

		put_fich(at, &f);
		if (f.fi == YSF_FI_COMM) {
			for (int i = 0; i < 49 * 5; i++)
				voice[i / 49][i % 49] = rnd() & 1;
			put_vd2(at, f.fn == 1 ? text : "**********", voice);
		} else {
			put_header(at, both, "PI1XYZ    PI1XYZ    ");
		}
	}
	for (int i = 0; i <= 8 * YSF_SPS; i++)
		G_TAPS[i] = (float)rrc((double)(i - 4 * YSF_SPS) / YSF_SPS);

	for (size_t n = 0; n < total; n++) {
		const int at = (int)n - (int)lead;
		double x = 0.0;

		for (int s = at / YSF_SPS - 5; s <= at / YSF_SPS + 5; s++) {
			const int t = at - s * YSF_SPS + 4 * YSF_SPS;

			if (s >= 0 && s < (int)sizeof(G_SYM) && t >= 0 && t <= 8 * YSF_SPS)
				x += (double)(G_TAPS[t] * (float)G_SYM[s]);
		}
		if (path == PATH_IF) {
			ph += 2.0 * C_PI * (12000.0 + 150.0 + x * 900.0) / YSF_RATE;	/* 150 Hz off */
			G_PCM[n] = 0.2f * (float)cos(ph) + 0.01f * noise();
			continue;
		}
		x = x * 0.08 + (at < 0 || n >= total - lead ? 0.1 : 0.004) * (double)noise();
		if (path == PATH_SPEECH) {
			de = a * de + (1.0 - a) * x;
			x = de;
			for (int k = 0; k < 2; k++) {
				const double y = h * (hp[k] + x - was[k]);

				was[k] = x;
				hp[k] = y;
				x = y;
			}
		}
		G_PCM[n] = (float)x;
	}
	return total;
}

static struct {
	bool muted;
	int mutes;
	int rx;
	int hooks;
} G_HOST;

static void host_mute(int rx, bool on, void *ud)
{
	(void)ud;
	G_HOST.muted = on;
	G_HOST.mutes += on ? 1 : 0;
	G_HOST.rx = rx;
}

static void host_hook(bool on, void *ud)
{
	(void)ud;
	G_HOST.hooks += on ? 1 : -1;
}

static void feed(size_t n)
{
	for (size_t i = 0; i < n; i += 700)
		c4fm_feed(&G_PCM[i], n - i < 700 ? n - i : 700, YSF_RATE, 255);
}

static void test_over(const char *call, enum path path, int rx)
{
	struct c4fm_status st;
	struct c4fm_heard h;
	const int before = c4fm_heard_count();

	G_HOST.mutes = 0;
	CHECK(c4fm_start(rx) == 0);
	feed(make_over(call, path));
	c4fm_get(&st);
	CHECK(st.running && st.audio && st.rx == rx && st.overs == 1 && !st.sync);
	CHECK(st.is_if == (path == PATH_IF));
	CHECK(strcmp(st.src, call) == 0 && st.dst[0] == '\0' && strcmp(st.down, "PI1XYZ") == 0);
	CHECK(strcmp(st.mode, "DN") == 0 && st.voice && st.ber < 1.0f);
	CHECK(G_HOST.mutes == 1 && G_HOST.rx == rx && G_HOST.muted == (path == PATH_IF));
	CHECK(c4fm_heard_count() == before + 1);
	CHECK(c4fm_heard_get(0, &h) && strcmp(h.call, call) == 0 && strcmp(h.via, "PI1XYZ") == 0 && !h.now);
	CHECK(h.ms == C_OVER_FRAMES * 100u);

	// Stopped in the middle: the receiver is heard again
	feed(C_MAX / 2);
	CHECK(G_HOST.muted);
	c4fm_get(&st);
	CHECK(st.sync && st.overs == 2);
	c4fm_stop();
	CHECK(!G_HOST.muted && G_HOST.hooks == 0);
	c4fm_get(&st);
	CHECK(!st.running && !st.sync);
	CHECK(c4fm_heard_get(0, &h) && !h.now);
}

static void test_noise(void)
{
	struct c4fm_status st;

	c4fm_start(0);
	G_HOST.mutes = 0;
	for (int k = 0; k < 6; k++) {
		for (int i = 0; i < C_MAX; i++)
			G_PCM[i] = 0.3f * noise();
		feed(C_MAX);
	}
	c4fm_get(&st);
	CHECK(st.overs == 0 && G_HOST.mutes == 0);
	c4fm_stop();
}

int main(void)
{
	const struct c4fm_host h = { .rx_mute = host_mute, .audio_hook = host_hook };
	char t[48];

	c4fm_init(&h);
	test_frames();
	test_over("PA3ABC", PATH_FLAT, 0);
	test_over("PE1NIB", PATH_SPEECH, 1);
	test_over("DL0XYZ", PATH_IF, 0);
	test_noise();
	c4fm_heard_clear();
	CHECK(c4fm_heard_count() == 0);
	CHECK(!c4fm_mode_warning("FM", t, sizeof(t)) && !c4fm_mode_warning("", t, sizeof(t)) &&
		!c4fm_mode_warning(NULL, t, sizeof(t)));
	CHECK(c4fm_mode_warning("USB", t, sizeof(t)) && strstr(t, "FM") != NULL);
	c4fm_shutdown();
	printf("test_c4fm: %s\n", G_FAILS == 0 ? "ok" : "FAILED");
	return G_FAILS == 0 ? 0 : 1;
}
