// SPDX-License-Identifier: GPL-3.0-or-later
//
// C4FM transmit. See c4fm_tx.h.
//

#include "core/c4fm_tx.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "core/c4fm_voc.h"
#include "core/fdv.h"		/* the call sign */
#include "core/resample.h"
#include "core/session.h"	/* SESSION_ERR_TX_INHIBIT */

#define C_TEST_FRAMES	100		/* 10 s */
#define C_MODE_MS	2500		/* the rig in FM-D by then */
#define C_KEY_MS	2000		/* keyed by then */
#define C_TEST_MS	15000		/* the test all sent by then, or no audio goes out */
#define C_END_MS	3000		/* the same for what follows PTT off */
#define C_TAIL_MS	200		/* PTT kept this long over the rig's audio buffer (network, Wi-Fi) */
#define C_BACK_MS	300		/* receiving again for this long before the mode goes back */
#define C_BACK_MAX_MS	2000
#define C_TEXT_MS	15000		/* how it ended stays readable this long */

// The speech's level: followed on loud frames only, so pauses and noise are not raised
#define C_TARGET	0.08f		/* RMS of full scale, as radios on the air have it */
#define C_LOUD		0.0015f		/* -56 dB: below is no speech */
#define C_GAIN_MAX	30.0f
#define C_PEAK		0.9f

#define C_VOICE_RATE	8000
#define C_QUEUE		64		/* voice frames waiting: about 15 of them do (the run-in and the header) */

enum step {
	STEP_IDLE,
	STEP_START,			/* asked for: looked at in the next pass */
	STEP_MODE,			/* FM-D asked for */
	STEP_KEY,			/* PTT asked for */
	STEP_SEND,
	STEP_TAIL,			/* all out here, the rig plays the last of it */
	STEP_BACK,			/* unkeyed: the mode goes back once it receives */
};

static struct c4fm_tx_host G_HOST;
static struct c4fm_tx_set G_SET = { .level_db = C4FM_TX_LEVEL_DEFAULT };

static struct {
	enum step step;
	int64_t now_ms;
	int64_t since;			/* this step began */
	bool test;
	bool armed;
	bool stop;			/* PTT off, or the test pressed again */
	bool again;			/* PTT on again before the last over was out */
	char notice[64];		/* the core's last one before */

	//
	// MAIN's mode before
	//
	bool put_back;
	int slot;
	struct radio_mode old;
	bool data;			/* what it was set to: FM-D, or FM */
	int fm_num;

	//
	// For the window
	//
	char text[128];
	bool bad;
	bool text_test;
	int64_t text_ms;
} G;

//
// The audio, on the thread that takes it (the session's); begun while it does not
//

static struct {
	struct ysf_tx tx;
	bool speech;
	atomic_bool ending;		/* PTT off: what is inside, then the end */

	//
	// The microphone
	//
	uint32_t rate;
	bool ready;			/* the resampler fits that rate */
	struct resampler down;
	float pcm[C4FM_VOC_N];
	int pcm_n;
	float level;			/* the speech's, RMS; 0 not heard yet */
	_Atomic float mic_db;
	bool flushed;

	//
	// Its voice frames
	//
	uint8_t q[C_QUEUE][49];
	unsigned int w;
	unsigned int r;
} A;

static void encode(void)
{
	float sq = 0.0f;
	float peak = 0.0f;
	float g;

	for (int i = 0; i < C4FM_VOC_N; i++) {
		sq += A.pcm[i] * A.pcm[i];
		peak = fmaxf(peak, fabsf(A.pcm[i]));
	}
	sq = sqrtf(sq / C4FM_VOC_N);
	// Up at once, down slowly: the loud parts of speech count
	if (sq > C_LOUD)
		A.level = A.level <= 0.0f ? sq : A.level + (sq > A.level ? 0.3f : 0.01f) * (sq - A.level);
	atomic_store_explicit(&A.mic_db, 20.0f * log10f(fmaxf(A.level, 1e-5f)), memory_order_relaxed);
	g = A.level > 0.0f ? fminf(C_TARGET / A.level, C_GAIN_MAX) : 1.0f;
	if (peak * g > C_PEAK)
		g = C_PEAK / peak;
	for (int i = 0; i < C4FM_VOC_N; i++)
		A.pcm[i] *= g;
	if (A.w - A.r < C_QUEUE) {
		if (!c4fm_voc_encode(A.pcm, A.q[A.w % C_QUEUE]))
			c4fm_voc_silence(A.q[A.w % C_QUEUE]);
		A.w++;
	}
}

static void take_mic(const float *in, size_t n, uint32_t rate)
{
	if (rate != A.rate) {
		A.ready = rate == C_VOICE_RATE || resampler_init(&A.down, rate, C_VOICE_RATE, 1) == 0;
		A.rate = rate;
	}
	if (!A.ready)
		return;
	for (size_t at = 0; at < n; at += 480) {
		const size_t m = n - at < 480 ? n - at : 480;
		float x[480 + 8];
		size_t got = m;

		if (rate == C_VOICE_RATE)
			memcpy(x, in + at, m * sizeof(x[0]));
		else
			got = resampler_process(&A.down, in + at, m, x, sizeof(x) / sizeof(x[0]));
		for (size_t i = 0; i < got; i++) {
			A.pcm[A.pcm_n++] = x[i];
			if (A.pcm_n == C4FM_VOC_N) {
				encode();
				A.pcm_n = 0;
			}
		}
	}
}

// The five voice frames of the next 100 ms
static bool voice(void *ud, uint8_t out[YSF_VOICE_MAX][49])
{
	const bool ending = atomic_load_explicit(&A.ending, memory_order_acquire);

	(void)ud;
	if (ending && !A.flushed) {
		// The last of the microphone, and a frame more for what the encoder holds
		for (int k = 0; k < 2; k++) {
			memset(A.pcm + A.pcm_n, 0, (size_t)(C4FM_VOC_N - A.pcm_n) * sizeof(A.pcm[0]));
			encode();
			A.pcm_n = 0;
		}
		A.flushed = true;
	}
	if (ending && A.w == A.r)
		return false;
	for (int k = 0; k < YSF_VOICE_MAX; k++) {
		if (A.r != A.w)
			memcpy(out[k], A.q[A.r++ % C_QUEUE], 49);
		else
			c4fm_voc_silence(out[k]);
	}
	return true;
}

static void fill(void *ud, float *buf, size_t n, uint32_t rate)
{
	(void)ud;
	if (A.speech && !atomic_load_explicit(&A.ending, memory_order_acquire))
		take_mic(buf, n, rate);
	ysf_tx_fill(&A.tx, buf, n, rate);
}

static const struct tx_audio_source C_SOURCE = { fill, NULL };

static bool audio_begin(bool speech)
{
	struct ysf_tx_opt o = { .level_db = G_SET.level_db, .invert = G_SET.invert, .deemph = G_SET.deemph,
		.frames = C_TEST_FRAMES, .voice = speech ? voice : NULL };

	if (speech && !c4fm_voc_encode_begin())
		return false;
	snprintf(o.call, sizeof(o.call), "%s", fdv_callsign());
	A.speech = speech;
	A.rate = 0;
	A.pcm_n = 0;
	A.level = 0.0f;
	A.flushed = false;
	A.w = A.r = 0;
	atomic_store(&A.mic_db, -99.0f);
	atomic_store(&A.ending, false);
	ysf_tx_start(&A.tx, &o);
	return true;
}

//
// Steps
//

static void go(enum step step)
{
	G.step = step;
	G.since = G.now_ms;
}

static void note(bool bad, const char *text)
{
	snprintf(G.text, sizeof(G.text), "%s", text);
	G.bad = bad;
	G.text_test = G.test;
	G.text_ms = G.now_ms;
	if (G_HOST.log != NULL) {
		char t[160];

		snprintf(t, sizeof(t), "C4FM transmit%s: %s", G.test ? " test" : "", text);
		G_HOST.log(t);
	}
}

static bool is_ours(const struct radio_mode *m)
{
	return m->valid && m->num == G.fm_num && (m->data > 0) == G.data;
}

static const struct radio_mode *main_mode(const struct c4fm_tx_in *in)
{
	return in->up && in->slot >= 0 && in->slot < RADIO_MAX_RX ? &in->st->rx[in->slot].mode[0] : NULL;
}

// The mode back, unless another was chosen meanwhile
static void restore(const struct c4fm_tx_in *in)
{
	const struct radio_mode *m = main_mode(in);

	if (G.put_back && m != NULL && is_ours(m) && in->slot == G.slot)
		G_HOST.set_mode(G.slot, G.old.num, G.old.data, G.old.filter, false);
	G.put_back = false;
}

// Unkeyed and the microphone back, from any step; the mode once the rig receives again
static void finish(bool bad, const char *text)
{
	if (G.step >= STEP_KEY)
		G_HOST.ptt(false);
	G_HOST.source(NULL);
	go(STEP_BACK);
	note(bad, text);
}

static int fm_of(const struct rig_def *def)
{
	for (size_t i = 0; def != NULL && i < def->n_modes; i++)
		if (strcmp(def->modes[i].name, "FM") == 0)
			return def->modes[i].num;
	return -1;
}

// Why the rig stopped or did not start: what the core says since the press, else text
static const char *why(const struct c4fm_tx_in *in, const char *text)
{
	return in->notice != NULL && in->notice[0] != '\0' && strcmp(in->notice, G.notice) != 0 ? in->notice : text;
}

static void key(void)
{
	int rc;

	if (!audio_begin(!G.test)) {
		finish(true, "the vocoder did not start");
		return;
	}
	G_HOST.source(&C_SOURCE);
	go(STEP_KEY);
	rc = G_HOST.ptt(true);
	if (rc != 0)
		finish(true, rc == SESSION_ERR_TX_INHIBIT ? "transmit is inhibited on this frequency or mode" :
			"the rig refused PTT");
}

static void start(const struct c4fm_tx_in *in)
{
	const struct radio_mode *m = main_mode(in);
	const int fm = fm_of(in->def);

	G.stop = false;
	snprintf(G.notice, sizeof(G.notice), "%s", in->notice != NULL ? in->notice : "");
	if (!in->up)
		finish(true, "the rig is not connected");
	else if (fdv_callsign()[0] == '\0')
		finish(true, "no call sign: MY CALL in the FreeDV window");
	else if (!in->audio)
		finish(true, "no TX audio on this connection (TX codec, microphone)");
	else if (in->ptt)
		finish(true, "the rig is transmitting already");
	else if (m == NULL || !m->valid)
		finish(true, "MAIN's mode is not known yet");
	else if (strncmp(m->name, "DV", 2) == 0)
		finish(true, "leave DV first: its repeater could not be put back");
	else if (fm < 0)
		finish(true, "this rig has no FM");
	else if (m->num == fm && (m->data > 0) == !G_SET.fm && m->filter == 1) {
		key();
	} else {
		// Ours from an over before with the other setting: the one before that stays
		if (!G.put_back || !is_ours(m)) {
			G.old = *m;
			G.slot = in->slot;
		}
		G.put_back = true;
		G.fm_num = fm;
		G.data = !G_SET.fm;
		go(STEP_MODE);
		if (G_HOST.set_mode(in->slot, fm, G.data ? 1 : 0, 1, false) != 0)
			finish(true, "the rig did not take FM");
	}
}

static void send_text(void)
{
	char t[128];

	snprintf(t, sizeof(t), "sending, %s in %s, level %d dB%s%s", A.tx.opt.call, G_SET.fm ? "FM" : "FM-D",
		A.tx.opt.level_db, A.tx.opt.invert ? ", inverted" : "", A.tx.opt.deemph ? ", de-emphasis" : "");
	note(false, t);
}

static void back(const struct c4fm_tx_in *in, int64_t t)
{
	G.stop = false;
	if (in->up && (in->ptt || t <= C_BACK_MS) && t <= C_BACK_MAX_MS)
		return;
	G.step = STEP_IDLE;
	if (!in->up)
		G.put_back = false;
	else if (!G.armed)
		restore(in);
	if (G.again && G.armed) {
		G.test = false;
		go(STEP_START);
	}
	G.again = false;
}

void c4fm_tx_pass(const struct c4fm_tx_in *in)
{
	const struct radio_mode *m = main_mode(in);
	int64_t t;

	G.now_ms = in->now_ms;
	t = G.now_ms - G.since;
	if (G.step == STEP_IDLE) {
		if (G.put_back && !G.armed)
			restore(in);
		return;
	}
	if (G.step == STEP_BACK) {
		back(in, t);
		return;
	}
	if (G.step != STEP_START && !in->up) {
		finish(true, "the connection is gone");
		return;
	}
	// The test ends at once, speech with what is inside
	if (G.stop && (G.test || G.step < STEP_KEY)) {
		finish(false, "stopped");
		return;
	}
	if (G.stop && !atomic_load(&A.ending)) {
		atomic_store_explicit(&A.ending, true, memory_order_release);
		G.since = G.now_ms;
		t = 0;
	}
	switch (G.step) {
	case STEP_START:
		start(in);
		break;
	case STEP_MODE:
		if (m != NULL && is_ours(m))
			key();
		else if (t > C_MODE_MS)
			finish(true, G.data ? "the rig did not take FM-D" : "the rig did not take FM");
		break;
	case STEP_KEY:
		if (in->ptt) {
			send_text();
			go(STEP_SEND);
		} else if (t > C_KEY_MS) {
			finish(true, why(in, "the rig did not transmit"));
		}
		break;
	case STEP_SEND:
		if (!in->ptt)
			finish(true, why(in, "unkeyed before the end"));
		else if (ysf_tx_done(&A.tx))
			go(STEP_TAIL);
		else if (G.test ? t > C_TEST_MS : G.stop && t > C_END_MS)
			finish(true, "no TX audio went out: is there a microphone?");
		break;
	case STEP_TAIL:
		if (t > in->latency_ms + C_TAIL_MS)
			finish(false, "sent");
		break;
	default:
		break;
	}
}

//
// The host's side
//

void c4fm_tx_init(const struct c4fm_tx_host *host)
{
	G_HOST = *host;
}

void c4fm_tx_get_settings(struct c4fm_tx_set *out)
{
	*out = G_SET;
}

void c4fm_tx_settings(const struct c4fm_tx_set *s)
{
	G_SET = *s;
	G_SET.level_db = s->level_db > C4FM_TX_LEVEL_MAX ? C4FM_TX_LEVEL_MAX :
		s->level_db < C4FM_TX_LEVEL_MIN ? C4FM_TX_LEVEL_MIN : s->level_db;
}

bool c4fm_tx_available(void)
{
	return c4fm_voc_can_encode();
}

void c4fm_tx_arm(bool on)
{
	G.armed = on && c4fm_voc_can_encode();
	if (!G.armed) {
		G.again = false;
		if (!G.test && G.step != STEP_IDLE)
			G.stop = true;		/* disarmed while keyed: the over ends as usual */
	}
}

bool c4fm_tx_armed(void)
{
	return G.armed;
}

int c4fm_tx_key(bool on)
{
	if (!on) {
		G.again = false;
		if (!G.test && G.step != STEP_IDLE)
			G.stop = true;
		return 0;
	}
	if (!G.armed || (G.step != STEP_IDLE && G.test))
		return -1;
	if (G.step != STEP_IDLE) {
		G.again = G.stop || G.step == STEP_BACK;	/* after the one still going out */
		return 0;
	}
	G.test = false;
	go(STEP_START);
	return 0;
}

void c4fm_tx_test(void)
{
	if (G.step == STEP_IDLE) {
		G.test = true;
		go(STEP_START);
	} else if (G.test) {
		G.stop = true;
	}
}

void c4fm_tx_end(void)
{
	if (G.step != STEP_IDLE && G.step != STEP_BACK)
		note(false, "stopped");
	if (G.step >= STEP_KEY && G.step != STEP_BACK)
		G_HOST.ptt(false);
	G_HOST.source(NULL);
	if (G.put_back)
		G_HOST.set_mode(G.slot, G.old.num, G.old.data, G.old.filter, true);
	G.put_back = false;
	G.again = false;
	G.stop = false;
	G.step = STEP_IDLE;
}

void c4fm_tx_get(struct c4fm_tx_status *out)
{
	out->armed = G.armed;
	out->keyed = G.again || (G.step != STEP_IDLE && G.step != STEP_BACK && !G.test && !G.stop);
	out->busy = G.step != STEP_IDLE;
	out->test = out->busy && G.test;
	out->on_air = G.step >= STEP_KEY && G.step <= STEP_TAIL;
	out->mic_db = out->on_air && !G.test ? atomic_load_explicit(&A.mic_db, memory_order_relaxed) : -99.0f;
}

bool c4fm_tx_text(char *out, size_t n)
{
	const bool show = G.text[0] != '\0' && (G.step != STEP_IDLE || G.now_ms - G.text_ms < C_TEXT_MS);

	if (show)
		snprintf(out, n, "%s: %s", G.text_test ? "TEST TX" : "TX C4FM", G.text);
	else if (n > 0)
		out[0] = '\0';
	return show && G.bad;
}
