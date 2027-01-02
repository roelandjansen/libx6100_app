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
#include "core/resample.h"
#include "core/ysf_demod.h"
#include "core/ysf_frame.h"
#include "core/ysf_tx.h"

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
	ysf_tx_fich(sym, &f);
	ysf_tx_header(sym, "**********", "PA3ABC", "PI1XYZ", "PI1XYZ-R1");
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
	ysf_tx_fich(sym, &f);
	ysf_tx_vd2(sym, "PE1XXX", vd2);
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
	ysf_tx_fich(sym, &f);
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

enum path { PATH_FLAT, PATH_SPEECH, PATH_RIGS, PATH_STEEP, PATH_HIGHER, PATH_IF };

// The lows cut as a rig does for speech: 12 dB an octave below 300 Hz
static double cut_lows(double x, double z[2])
{
	const double w = 2.0 * C_PI * 300.0 / YSF_RATE;
	const double al = sin(w) / sqrt(2.0);
	const double b0 = (1.0 + cos(w)) / 2.0 / (1.0 + al);
	const double y = b0 * x + z[0];

	z[0] = -2.0 * b0 * x + 2.0 * cos(w) / (1.0 + al) * y + z[1];
	z[1] = b0 * x - (1.0 - al) / (1.0 + al) * y;
	return y;
}

// Steep ones, from low to 3000 Hz at 36 dB an octave (Butterworth), with the delays that go with them
static double steep(double x, double low, double z[6][2])
{
	for (int i = 0; i < 6; i++) {
		const bool lows = i < 3;
		const double w = 2.0 * C_PI * (lows ? low : 3000.0) / YSF_RATE;
		const double al = sin(w) * cos(C_PI * (2 * (i % 3) + 1) / 12.0);
		const double b0 = (lows ? 1.0 + cos(w) : 1.0 - cos(w)) / 2.0 / (1.0 + al);
		const double b1 = lows ? -2.0 * b0 : 2.0 * b0;
		const double y = b0 * x + z[i][0];

		z[i][0] = b1 * x + 2.0 * cos(w) / (1.0 + al) * y + z[i][1];
		z[i][1] = b0 * x - (1.0 - al) / (1.0 + al) * y;
		x = y;
	}
	return x;
}

// Header, DN frames, terminator, noise before and after; samples made
static size_t make_over(const char *call, enum path path)
{
	static int8_t G_SYM[C_OVER_FRAMES * YSF_FRAME_SYMS];
	static float G_TAPS[8 * YSF_SPS + 1];
	uint8_t voice[5][49] = { { 0 } };
	const size_t lead = 2 * YSF_FRAME_SYMS * YSF_SPS;
	const size_t total = lead + sizeof(G_SYM) * YSF_SPS + lead;
	double ph = 0.0;
	double de = 0.0;
	double hp[2] = { 0.0, 0.0 };
	double was[2] = { 0.0, 0.0 };
	double cut[3][2] = { { 0.0 } };
	double edge[2][6][2] = { { { 0.0 } } };
	const double a = exp(-1.0 / (530e-6 * YSF_RATE));
	const double h = exp(-2.0 * C_PI * 200.0 / YSF_RATE);

	for (int k = 0; k < C_OVER_FRAMES; k++) {
		struct ysf_fich f = { .fi = k == 0 ? YSF_FI_HEADER : k == C_OVER_FRAMES - 1 ? YSF_FI_TERM : YSF_FI_COMM,
			.ft = 6, .fn = (uint8_t)(k == 0 ? 0 : (k - 1) % 7), .dt = YSF_DT_VD2 };
		int8_t *at = &G_SYM[k * YSF_FRAME_SYMS];

		ysf_tx_fich(at, &f);
		if (f.fi == YSF_FI_COMM) {
			for (int i = 0; i < 49 * 5; i++)
				voice[i / 49][i % 49] = rnd() & 1;
			ysf_tx_vd2(at, f.fn == 1 ? call : "**********", voice);
		} else {
			ysf_tx_header(at, "**********", call, "PI1XYZ", "PI1XYZ");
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
		if (path == PATH_RIGS) {		/* the transmitter's speech filter, then the receiver's */
			for (int k = 0; k < 2; k++)
				x = cut_lows(x, cut[k]);
			de = a * de + (1.0 - a) * x;
			x = cut_lows(de, cut[2]);
		}
		if (path == PATH_STEEP || path == PATH_HIGHER) {		/* two rigs with steep ones */
			const double low = path == PATH_STEEP ? 200.0 : 400.0;

			de = a * de + (1.0 - a) * steep(x, low, edge[0]);
			x = steep(de, low, edge[1]);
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

//
// The test signal (addition 97): from its audio through an FM transmitter of 5 kHz at full
// scale, as the 12 kHz IF another receiver gives: its call sign, deviation, error, polarity
//

enum rig_tx { RIG_FLAT, RIG_RAISES };	/* the transmitter as it should be, or with pre-emphasis */

static void test_signal(uint32_t rate, int level_db, bool invert, bool deemph, enum rig_tx rig)
{
	static struct ysf_tx G_T;
	static float G_IN[3 * 48000];
	struct ysf_tx_opt o = { .call = "PA3ABC", .level_db = level_db, .invert = invert, .deemph = deemph, .frames = 12 };
	struct c4fm_status st;
	struct resampler rs;
	const size_t n = 2 * rate;
	size_t m = n;
	float peak = 0.0f;
	double ph = 0.0;
	const float dev = 5000.0f * powf(10.0f, (float)level_db / 20.0f);
	const bool flat = !deemph && rig == RIG_FLAT;
	const double a = exp(-1.0 / (530e-6 * YSF_RATE));
	double was = 0.0;

	ysf_tx_start(&G_T, &o);
	CHECK(!ysf_tx_done(&G_T));
	for (size_t i = 0; i < n; i += 480)
		ysf_tx_fill(&G_T, &G_IN[i], n - i < 480 ? n - i : 480, rate);
	CHECK(ysf_tx_done(&G_T) && fabsf(G_IN[n - 1]) < 1e-6f);
	for (size_t i = 0; i < n; i++)
		peak = fmaxf(peak, fabsf(G_IN[i]));
	if (flat)
		CHECK(peak < 1.0f && peak > 1.5f * dev / 5000.0f);
	memcpy(G_PCM, G_IN, n * sizeof(G_IN[0]));
	if (rate != YSF_RATE) {
		CHECK(resampler_init(&rs, rate, YSF_RATE, 1) == 0);
		m = resampler_process(&rs, G_IN, n, G_PCM, C_MAX);
	}
	for (size_t i = 0; i < m; i++) {
		double x = (double)G_PCM[i];

		if (rig == RIG_RAISES) {
			x = (x - a * was) / (1.0 - a);	/* the de-emphasis the other way */
			was = (double)G_PCM[i];
		}
		ph += 2.0 * C_PI * (12000.0 + 5000.0 * x) / YSF_RATE;
		G_PCM[i] = 0.2f * (float)cos(ph);
	}
	CHECK(c4fm_start(0) == 0);
	feed(m);
	c4fm_get(&st);
	printf("  %5u Hz %3d dB%s%s: peak %.2f, deviation %.0f of %.0f Hz, error %.0f %%, BER %.1f\n", (unsigned int)rate,
		level_db, invert ? " inverted" : "", deemph ? " de-emphasis" : rig == RIG_RAISES ? " not flat" : "", (double)peak, (double)st.dev_hz,
		(double)dev, (double)st.err_pct, (double)st.ber);
	if (flat || deemph) {
		CHECK(st.is_if && st.overs == 1 && strcmp(st.src, "PA3ABC") == 0 && st.ber < 0.1f);
		CHECK(st.inverted == invert);
		CHECK(fabsf(st.dev_hz - dev) < 0.03f * dev && st.err_pct < 10.0f);
	} else {
		CHECK(st.overs == 0 || st.err_pct > 30.0f);	/* not flat: this must show */
	}
	c4fm_stop();
}

// A recording (addition 101): 2 s of an over at 16 kHz, a WAV with just that in it, and one that
// c4fm_stop() ends
static void test_record(void)
{
	static float G_IN[16000];
	static uint8_t G_B[80000];
	char path[] = "/tmp/test_c4fm_XXXXXX";
	char wav[64];
	struct c4fm_status st;
	const int fd = mkstemp(path);
	size_t n;
	FILE *f;

	CHECK(fd >= 0);
	snprintf(wav, sizeof(wav), "%s.wav", path);
	CHECK(!c4fm_record(wav, 2));		/* not receiving */
	CHECK(c4fm_start(0) == 0);
	c4fm_set_codec(0x04);
	CHECK(c4fm_record(wav, 2) && !c4fm_record(wav, 2));
	for (int i = 0; i < 16000; i++)
		G_IN[i] = i == 7 ? 1.5f : (float)(i % 100) / 32768.0f;
	c4fm_feed(NULL, 0, 16000, 255);
	c4fm_get(&st);
	CHECK(st.rec_s == 2);
	c4fm_feed(G_IN, 16000, 16000, 255);
	c4fm_get(&st);
	CHECK(st.rec_s == 1 && (f = fopen(wav, "rb")) == NULL);	/* not there until complete */
	c4fm_feed(G_IN, 16000, 16000, 255);
	c4fm_get(&st);
	CHECK(st.rec_s == 0);
	CHECK((f = fopen(wav, "rb")) != NULL);
	n = f != NULL ? fread(G_B, 1, sizeof(G_B), f) : 0;
	if (f != NULL)
		fclose(f);
	CHECK(n > 64044 && memcmp(G_B, "RIFF", 4) == 0 && memcmp(G_B + 36, "data", 4) == 0);
	CHECK(G_B[4] + 256u * G_B[5] + 65536u * G_B[6] == n - 8 && G_B[40] + 256u * G_B[41] + 65536u * G_B[42] == 64000);
	CHECK(G_B[24] + 256 * G_B[25] == 16000 && G_B[44 + 2 * 55] == 55 && G_B[44 + 14] == 0xff && G_B[44 + 15] == 0x7f);
	CHECK(memcmp(G_B + 64044, "LIST", 4) == 0 && strstr((const char *)G_B + 64064, "codec 0x04, 2.00 s") != NULL);
	CHECK(c4fm_record(wav, 30));
	c4fm_feed(G_IN, 8000, 16000, 255);
	c4fm_stop();
	CHECK((f = fopen(wav, "rb")) != NULL && fread(G_B, 1, sizeof(G_B), f) > 16044 && G_B[40] + 256 * G_B[41] == 16000);
	if (f != NULL)
		fclose(f);
	(void)remove(wav);
	(void)remove(path);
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
	struct c4fm_status st;

	c4fm_init(&h);
	test_frames();
	test_over("PA3ABC", PATH_FLAT, 0);
	test_over("PE1NIB", PATH_SPEECH, 1);
	test_over("DL0XYZ", PATH_IF, 0);
	test_over("PA1RIG", PATH_RIGS, 0);
	test_over("ON4ALL", PATH_STEEP, 1);
	test_over("F4RIG", PATH_HIGHER, 0);
	test_noise();
	test_record();
	test_signal(48000, -12, false, false, RIG_FLAT);
	test_signal(48000, YSF_TX_LEVEL_MAX, true, false, RIG_FLAT);
	test_signal(44100, -9, false, false, RIG_FLAT);
	test_signal(16000, -9, false, false, RIG_FLAT);
	test_signal(48000, -12, false, true, RIG_RAISES);
	test_signal(48000, -18, false, false, RIG_RAISES);
	c4fm_heard_clear();
	CHECK(c4fm_heard_count() == 0);
	CHECK(!c4fm_mode_warning("FM", t, sizeof(t)) && !c4fm_mode_warning("", t, sizeof(t)) &&
		!c4fm_mode_warning(NULL, t, sizeof(t)));
	CHECK(c4fm_mode_warning("USB", t, sizeof(t)) && strstr(t, "FM") != NULL);
	c4fm_set_codec(0x40);
	c4fm_get(&st);
	CHECK(st.opus);
	c4fm_set_codec(0x04);
	c4fm_get(&st);
	CHECK(!st.opus);
	c4fm_shutdown();
	printf("test_c4fm: %s\n", G_FAILS == 0 ? "ok" : "FAILED");
	return G_FAILS == 0 ? 0 : 1;
}
