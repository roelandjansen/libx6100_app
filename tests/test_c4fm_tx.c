// SPDX-License-Identifier: GPL-3.0-or-later
//
// Host test (addition 98): C4FM transmit against a rig made here: the test signal and, where the
// vocoder is built in (make test MBE=1), speech from the microphone: mode, PTT and audio in their
// order, what goes out received again, and every way an over can end early
//

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/c4fm.h"
#include "core/c4fm_tx.h"
#include "core/c4fm_voc.h"
#include "core/fdv.h"
#include "core/ysf_demod.h"
#include "core/ysf_frame.h"

static int G_FAILS;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
		G_FAILS++; \
	} \
} while (0)

#define C_RATE		48000
#define C_MS		(C_RATE / 1000)
#define C_MAX		(20 * C_RATE)
#define C_FM		5
#define C_USB		1

//
// The rig: takes a mode after 60 ms, PTT after 40
//

static struct {
	struct radio_state st;
	struct rig_def def;
	bool up;
	bool ptt;
	bool want_ptt;
	int64_t ptt_ms;
	struct radio_mode next;
	int64_t mode_ms;
	bool deaf;			/* takes no mode */
	int refuse;			/* PTT */
	int at_end;			/* modes set with the disconnect */
	const char *notice;
	const struct tx_audio_source *src;
	int64_t now;
	int64_t off_ms;			/* unkeyed at */
	int64_t quiet_ms;		/* the last sound at */
	float mic_gain;
	float out[C_MAX];
	size_t out_n;
	bool keyed_in_fm;
} R;

static int rig_ptt(bool on)
{
	if (on && R.refuse != 0)
		return R.refuse;
	R.want_ptt = on;
	R.ptt_ms = R.now + 40;
	if (on)
		R.keyed_in_fm = R.st.rx[0].mode[0].num == C_FM;
	if (!on) {
		R.ptt = false;
		R.off_ms = R.now;
	}
	return 0;
}

static int rig_source(const struct tx_audio_source *src)
{
	R.src = src;
	return 0;
}

static int rig_mode(int slot, int num, int data, int filter, bool at_end)
{
	CHECK(slot == 0);
	R.at_end += at_end ? 1 : 0;
	if (R.deaf)
		return 0;
	R.next = (struct radio_mode){ .valid = true, .num = num, .data = data, .filter = filter };
	snprintf(R.next.name, sizeof(R.next.name), "%s", num == C_FM ? "FM" : "USB");
	R.mode_ms = R.now + 60;
	return 0;
}

static void rig_reset(const char *mode, int data)
{
	static struct rig_mode G_MODES[2];

	memset(&R, 0, sizeof(R));
	snprintf(G_MODES[0].name, sizeof(G_MODES[0].name), "USB");
	G_MODES[0].num = C_USB;
	snprintf(G_MODES[1].name, sizeof(G_MODES[1].name), "FM");
	G_MODES[1].num = C_FM;
	memcpy(R.def.modes, G_MODES, sizeof(G_MODES));
	R.def.n_modes = 2;
	R.up = true;
	R.notice = "";
	R.mic_gain = 1.0f;
	R.now = 1000;
	R.st.rx[0].mode[0] = (struct radio_mode){ .valid = true, .num = strcmp(mode, "FM") == 0 ? C_FM : C_USB, .data = data, .filter = 2 };
	snprintf(R.st.rx[0].mode[0].name, sizeof(R.st.rx[0].mode[0].name), "%s", mode);
}

// Speech as far as the vocoder is concerned: 130 Hz with formants, 300 ms on and 300 off
static float mic(size_t i)
{
	const double t = (double)i / C_RATE;
	double x = 0.0;

	if (fmod(t, 0.6) >= 0.3)
		return 0.0f;
	for (int k = 1; k < 25; k++) {
		const double f = 130.0 * k;

		x += sin(2.0 * 3.14159265358979 * f * t) * (exp(-pow((f - 600.0) / 250.0, 2)) + 0.5 * exp(-pow((f - 1500.0) / 300.0, 2)) + 0.05);
	}
	return (float)(0.05 * x);
}

// The rig, its audio and the transmitter, 20 ms at a time
static void run(int ms)
{
	for (; ms > 0; ms -= 20) {
		const struct c4fm_tx_in in = { .up = R.up, .audio = true, .ptt = R.ptt, .st = &R.st, .def = &R.def, .slot = 0,
			.notice = R.notice, .latency_ms = 150, .now_ms = R.now };

		if (R.next.valid && R.now >= R.mode_ms) {
			R.st.rx[0].mode[0] = R.next;
			R.next.valid = false;
		}
		if (R.want_ptt && !R.ptt && R.now >= R.ptt_ms)
			R.ptt = true;
		if (R.ptt && R.out_n + 20 * C_MS <= C_MAX) {
			float *b = &R.out[R.out_n];

			for (size_t i = 0; i < 20 * C_MS; i++)
				b[i] = R.mic_gain * mic(R.out_n + i);
			if (R.src != NULL)
				R.src->fill(R.src->ud, b, 20 * C_MS, C_RATE);
			R.out_n += 20 * C_MS;
			for (size_t i = 0; i < 20 * C_MS; i++)
				if (fabsf(b[i]) > 1e-4f)
					R.quiet_ms = R.now;
		}
		c4fm_tx_pass(&in);
		R.now += 20;
	}
}

//
// What went out, received: frames, and the speech decoded
//

static struct {
	struct ysf_frame_rx rx;
	int frames;
	bool header;
	bool term;
	char src[YSF_CALL_MAX];
	float speech[C_MAX / 6];
	size_t n;
} H;

static bool on_frame(const struct ysf_demod_frame *d, void *ud)
{
	struct ysf_frame f;

	(void)ud;
	if (d->first)
		ysf_frame_reset(&H.rx);
	if (!ysf_frame_decode(&H.rx, d->sym, &f))
		return false;
	H.frames++;
	H.header = H.header || H.rx.fich.fi == YSF_FI_HEADER;
	H.term = H.term || H.rx.fich.fi == YSF_FI_TERM;
	snprintf(H.src, sizeof(H.src), "%s", H.rx.src);
	for (int k = 0; k < f.voice_n; k++)
		if (H.n + C4FM_VOC_N <= C_MAX / 6 && c4fm_voc_decode(&f.voice[k], &H.speech[H.n]))
			H.n += C4FM_VOC_N;
	return H.rx.fich.fi != YSF_FI_TERM;
}

static void receive(void)
{
	struct ysf_demod *d = ysf_demod_new();

	memset(&H, 0, sizeof(H));
	c4fm_voc_decode_reset();
	for (size_t i = 0; i < R.out_n; i += 480)
		ysf_demod_push(d, &R.out[i], 480, on_frame, NULL);
	ysf_demod_free(d);
}

static bool text_has(const char *what)
{
	char t[160];

	c4fm_tx_text(t, sizeof(t));
	if (strstr(t, what) != NULL)
		return true;
	fprintf(stderr, "  text: %s\n", t);
	return false;
}

static bool mode_is(int num, int data, int filter)
{
	const struct radio_mode *m = &R.st.rx[0].mode[0];

	return m->num == num && m->data == data && m->filter == filter;
}

static bool idle(void)
{
	struct c4fm_tx_status st;

	c4fm_tx_get(&st);
	return !st.busy && !st.on_air && !st.keyed && !R.ptt && !R.want_ptt && R.src == NULL;
}

//
// The test signal
//

static void test_test(void)
{
	struct c4fm_tx_status st;

	rig_reset("USB", 0);
	c4fm_tx_test();
	run(3000);
	c4fm_tx_get(&st);
	CHECK(st.test && st.on_air && !st.armed && !st.keyed && R.ptt && R.keyed_in_fm && mode_is(C_FM, 1, 1));
	run(10000);
	CHECK(idle() && mode_is(C_USB, 0, 2) && text_has("sent"));
	CHECK(R.off_ms - R.quiet_ms >= 300);
	receive();
	CHECK(H.header && H.term && H.frames == 102 && strcmp(H.src, "PA3ABC") == 0);

	// A second press; FM already there with another filter; the mode changed by hand stays
	rig_reset("FM", 1);
	c4fm_tx_test();
	run(2000);
	CHECK(R.ptt && mode_is(C_FM, 1, 1));
	c4fm_tx_test();
	run(1000);
	CHECK(idle() && mode_is(C_FM, 1, 2) && text_has("stopped"));
	c4fm_tx_test();
	run(2000);
	rig_mode(0, C_USB, 1, 3, false);
	run(200);
	c4fm_tx_test();
	run(1000);
	CHECK(idle() && mode_is(C_USB, 1, 3));
}

static void test_refused(void)
{
	rig_reset("DV", 0);
	c4fm_tx_test();
	run(1000);
	CHECK(idle() && mode_is(C_USB, 0, 2) && R.out_n == 0 && text_has("DV"));

	rig_reset("USB", 0);
	R.deaf = true;
	c4fm_tx_test();
	run(4000);
	CHECK(idle() && R.out_n == 0 && text_has("did not take FM-D"));

	rig_reset("USB", 0);
	R.refuse = -5;
	c4fm_tx_test();
	run(2000);
	CHECK(idle() && mode_is(C_USB, 0, 2) && text_has("refused PTT"));

	rig_reset("USB", 0);
	fdv_set_callsign("");
	c4fm_tx_test();
	run(1000);
	CHECK(idle() && text_has("call sign"));
	fdv_set_callsign("PA3ABC");

	// Unkeyed by a guard, the rig gone, a disconnect
	rig_reset("USB", 0);
	c4fm_tx_test();
	run(2000);
	R.ptt = R.want_ptt = false;
	R.notice = "PTT timeout";
	run(1000);
	CHECK(idle() && mode_is(C_USB, 0, 2) && text_has("PTT timeout"));
	rig_reset("USB", 0);
	c4fm_tx_test();
	run(2000);
	R.up = false;
	run(1000);
	CHECK(idle() && text_has("connection is gone"));
	rig_reset("USB", 0);
	c4fm_tx_test();
	run(2000);
	c4fm_tx_end();
	CHECK(idle() && R.at_end == 1 && R.next.num == C_USB && R.next.filter == 2);
}

//
// Speech
//

static float rms(const float *x, size_t n)
{
	float sq = 0.0f;

	for (size_t i = 0; i < n; i++)
		sq += x[i] * x[i];
	return sqrtf(sq / (float)n);
}

static void speech_over(float gain)
{
	struct c4fm_tx_status st;
	float on = 0.0f;
	float off = 0.0f;
	size_t late = 0;
	size_t i;

	R.mic_gain = gain;
	R.out_n = 0;
	CHECK(c4fm_tx_key(true) == 0);
	run(3100);
	c4fm_tx_get(&st);
	CHECK(st.keyed && st.on_air && !st.test && R.ptt && mode_is(C_FM, 1, 1));
	c4fm_tx_key(false);
	run(40);
	c4fm_tx_get(&st);
	CHECK(!st.keyed && st.on_air && R.ptt);		/* the rest still goes out */
	run(1600);
	CHECK(idle() && mode_is(C_FM, 1, 1) && R.off_ms - R.quiet_ms >= 300);	/* left in FM-D between overs */
	receive();
	CHECK(H.header && H.term && strcmp(H.src, "PA3ABC") == 0);
	// The five bursts back, in their rhythm: the first sound tells where they are
	while (late < H.n && fabsf(H.speech[late]) < 0.02f)
		late++;
	for (i = 0; i < 4; i++) {
		on += rms(&H.speech[late + i * 4800 + 480], 1440) / 4.0f;
		off += rms(&H.speech[late + i * 4800 + 2400 + 640], 1440) / 4.0f;
	}
	printf("  speech, microphone x %-5.3g shown as %3.0f dB: %zu ms decoded, first sound at %zu ms, on %.3f, off %.4f\n", (double)gain,
		(double)st.mic_db, H.n / 8, late / 8, (double)on, (double)off);
	CHECK(H.n / 8 >= 3100 - 300 && H.n / 8 <= 3400 && late / 8 < 120);
	CHECK(on > 0.02f && on < 0.3f && off < on / 10.0f);
}

static void test_speech(void)
{
	struct c4fm_tx_status st;

	rig_reset("USB", 0);
	c4fm_tx_arm(true);
	CHECK(c4fm_tx_armed());
	speech_over(1.0f);
	speech_over(0.03f);		/* a soft microphone */
	speech_over(5.0f);

	// Keyed again while the over before is going out: after it
	R.out_n = 0;
	c4fm_tx_key(true);
	run(1000);
	c4fm_tx_key(false);
	run(100);
	c4fm_tx_key(true);
	c4fm_tx_get(&st);
	CHECK(st.keyed);
	run(2500);
	c4fm_tx_get(&st);
	CHECK(st.keyed && st.on_air && R.ptt);
	// Disarmed while keyed: the over ends, then the mode goes back
	c4fm_tx_arm(false);
	run(2000);
	CHECK(idle() && mode_is(C_USB, 0, 2));
	CHECK(c4fm_tx_key(true) != 0);

	// Shorter than the run-in: a whole over all the same
	c4fm_tx_arm(true);
	R.out_n = 0;
	c4fm_tx_key(true);
	run(200);
	c4fm_tx_key(false);
	run(2000);
	receive();
	CHECK(idle() && H.header && H.term);
	c4fm_tx_end();
	CHECK(R.at_end == 1 && R.next.num == C_USB);
	c4fm_tx_arm(false);
}

int main(void)
{
	const struct c4fm_tx_host h = { rig_ptt, rig_source, rig_mode, NULL };

	c4fm_tx_init(&h);
	fdv_set_callsign("PA3ABC");
	test_test();
	test_refused();
	if (c4fm_tx_available()) {
		test_speech();
	} else {
		c4fm_tx_arm(true);
		CHECK(!c4fm_tx_armed() && c4fm_tx_key(true) != 0);
		printf("  no speech tested: built without the vocoder (make test MBE=1)\n");
	}
	printf("test_c4fm_tx: %s\n", G_FAILS == 0 ? "ok" : "FAILED");
	return G_FAILS == 0 ? 0 : 1;
}
