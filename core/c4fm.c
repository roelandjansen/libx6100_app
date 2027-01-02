// SPDX-License-Identifier: GPL-3.0-or-later
//
// C4FM receive. See c4fm.h.
//

#include "core/c4fm.h"

#include <math.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "core/audio_decode.h"
#include "core/c4fm_voc.h"
#include "core/resample.h"
#include "core/udp_socket.h"	/* clock_mono_ms */
#include "core/wav_out.h"
#include "core/ysf_demod.h"
#include "core/ysf_frame.h"

#define C_SPEECH_N	C4FM_VOC_N	/* 20 ms at the vocoder's 8 kHz */
#define C_SPEECH_RATE	8000
#define C_OUT_RATE	48000
#define C_SPK		(C_OUT_RATE / 2)	/* 500 ms for the playback mix; more is dropped */
#define C_CUSHION_MS	120		/* silence before the first speech: frames come 100 ms apart, give or take a pass and the network */
#define C_QUIET_MS	500		/* no audio this long: the signal is over */
#define C_CHUNK		1024
#define C_RMS_N		4800		/* the level, over 100 ms */
#define C_REC_LATE_MS	5000		/* a recording ends this long after it should have, without audio too */
// Speech: brought to about the same level for every station
#define C_TARGET	0.14f		/* RMS of full scale */
#define C_GAIN_MAX	6.0f		/* over the vocoder's own full scale */

static struct c4fm_host G_HOST;

// The recording (addition 101)
static struct {
	struct wav_out w;
	char path[256];
	int seconds;			/* 0: none asked for */
	uint32_t rate;			/* 0: no audio yet */
	int64_t from;
	bool sync;
	char syncs[160];		/* when it was there, seconds */
} G_REC;
static uint8_t G_CODEC;

static struct {
	struct ysf_demod *demod;
	struct ysf_frame_rx rx;
	struct c4fm_status st;

	//
	// In
	//
	uint32_t in_rate;
	struct resampler in;		/* to 48 kHz, where the rig's audio is not */
	double sq;
	int sq_n;
	int64_t audio_ms;		/* audio last came */

	//
	// The over
	//
	bool over;			/* one is going on */
	int entry;			/* it is heard[0] */
	time_t over_at;
	uint32_t over_frames;
	bool muted;
	int dry;			/* times the speech ran out within it */

	//
	// Out
	//
	struct resampler out;
	float speech_level;		/* the station's, RMS */
	float spk[C_SPK];
	_Atomic size_t spk_w;		/* samples written, ever */
	_Atomic size_t spk_r;		/* samples read, ever */
	double spk_phase;		/* audio callback only */
	_Atomic int gain;		/* the receiver's AF 0-255 */
} G;

static struct {
	struct c4fm_heard e[C4FM_HEARD_MAX];
	int n;
	uint32_t seq;
} G_HEARD;

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static void say(const char *fmt, ...)
{
	char t[160];
	va_list ap;

	if (G_HOST.log == NULL)
		return;
	va_start(ap, fmt);
	vsnprintf(t, sizeof(t), fmt, ap);
	va_end(ap);
	G_HOST.log(t, G_HOST.ud);
}

static void mute(bool on)
{
	if (on == G.muted)
		return;
	G.muted = on;
	if (G_HOST.rx_mute != NULL)
		G_HOST.rx_mute(G.st.rx, on, G_HOST.ud);
}

//
// Speech out
//

static void spk_put(const float *v, size_t n)
{
	const size_t w = atomic_load_explicit(&G.spk_w, memory_order_relaxed);
	const size_t r = atomic_load_explicit(&G.spk_r, memory_order_acquire);

	if (C_SPK - (w - r) < n)
		return;
	for (size_t i = 0; i < n; i++)
		G.spk[(w + i) % C_SPK] = v != NULL ? v[i] : 0.0f;
	atomic_store_explicit(&G.spk_w, w + n, memory_order_release);
}

static void speech_reset(void)
{
	c4fm_voc_decode_reset();
	G.speech_level = 0.0f;
}

static void speech_frame(const struct ysf_voice *v)
{
	float pcm[C_SPEECH_N];
	float out[C_SPEECH_N * C_OUT_RATE / C_SPEECH_RATE + 64];
	float sq = 0.0f;
	float g;
	size_t n;

	if (!c4fm_voc_decode(v, pcm))
		return;
	// Its level, followed while there is speech
	for (int i = 0; i < C_SPEECH_N; i++)
		sq += pcm[i] * pcm[i];
	sq = sqrtf(sq / C_SPEECH_N);
	if (sq > 0.01f)
		G.speech_level = G.speech_level <= 0.0f ? sq : G.speech_level + (sq > G.speech_level ? 0.2f : 0.01f) * (sq - G.speech_level);
	g = G.speech_level > 0.0f ? C_TARGET / G.speech_level : 1.0f;
	g = g > C_GAIN_MAX ? C_GAIN_MAX : g;
	for (int i = 0; i < C_SPEECH_N; i++) {
		const float x = pcm[i] * g;

		pcm[i] = x > 0.95f ? 0.95f : x < -0.95f ? -0.95f : x;
	}
	n = resampler_process(&G.out, pcm, C_SPEECH_N, out, sizeof(out) / sizeof(out[0]));
	spk_put(out, n);
}

bool c4fm_has_voice(void)
{
	return c4fm_voc_can_decode();
}

void c4fm_audio_mix(float *stereo, size_t frames, uint32_t rate)
{
	const size_t w = atomic_load_explicit(&G.spk_w, memory_order_acquire);
	size_t r = atomic_load_explicit(&G.spk_r, memory_order_relaxed);
	const double step = rate > 0 ? (double)C_OUT_RATE / (double)rate : 1.0;
	const float g = (float)atomic_load_explicit(&G.gain, memory_order_relaxed) / 255.0f;

	for (size_t i = 0; i < frames && r < w; i++) {
		const float v = G.spk[r % C_SPK] * g;

		stereo[2 * i] += v;
		stereo[2 * i + 1] += v;
		G.spk_phase += step;
		while (G.spk_phase >= 1.0 && r < w) {
			G.spk_phase -= 1.0;
			r++;
		}
	}
	atomic_store_explicit(&G.spk_r, r, memory_order_release);
}

//
// The over and the heard list
//

static void heard_changed(void)
{
	G_HEARD.seq++;
}

// The call sign is known: a line in the list, from the over's start
static void heard_add(void)
{
	struct c4fm_heard *h = &G_HEARD.e[0];

	if (G_HEARD.n < C4FM_HEARD_MAX)
		G_HEARD.n++;
	memmove(&G_HEARD.e[1], &G_HEARD.e[0], (size_t)(G_HEARD.n - 1) * sizeof(G_HEARD.e[0]));
	memset(h, 0, sizeof(*h));
	h->at = G.over_at;
	h->now = true;
	G.entry = 1;
}

static void heard_follow(void)
{
	struct c4fm_heard *h = &G_HEARD.e[0];

	if (G.st.src[0] == '\0')
		return;
	if (G.entry != 0 && strcmp(h->call, G.st.src) != 0) {
		h->now = false;			/* another station without an end between them */
		G.entry = 0;
		G.over_at = time(NULL);
		G.over_frames = 0;
	}
	if (G.entry == 0) {
		heard_add();
		say("C4FM: %s heard, %s%s%s", G.st.src, G.st.mode, G.st.down[0] != '\0' ? " via " : "", G.st.down);
	}
	h->ms = G.over_frames * 100u;
	memcpy(h->call, G.st.src, sizeof(h->call));
	memcpy(h->mode, G.st.mode, sizeof(h->mode));
	memcpy(h->via, G.st.down, sizeof(h->via));
	heard_changed();
}

static void over_begin(void)
{
	G.over = true;
	G.dry = 0;
	G.entry = 0;
	G.over_at = time(NULL);
	G.over_frames = 0;
	G.st.overs++;
	G.st.ber = 0.0f;
	G.st.src[0] = G.st.dst[0] = G.st.down[0] = G.st.up[0] = '\0';
	G.st.sync = true;
	speech_reset();
	resampler_reset(&G.out);
	mute(true);
}

static void over_end(void)
{
	if (!G.over)
		return;
	G.over = false;
	if (G.dry > 1)		/* the first is its start */
		say("C4FM: the speech ran dry %d times", G.dry - 1);
	G.st.sync = false;
	if (G.entry != 0) {
		G_HEARD.e[0].now = false;
		heard_changed();
	}
	G.entry = 0;
	mute(G.st.is_if);		/* the IF stays off the speaker */
}

static void call_from(char *to, const char *from)
{
	// Ten stars: to everyone. Direct stations send their own or stars for the repeater
	snprintf(to, C4FM_CALL_MAX, "%s", from[0] == '*' ? "" : from);
}

static void show_over(const struct ysf_frame *f)
{
	const struct ysf_fich *h = &G.rx.fich;
	int bits = 200;
	int errs = f->fich_errs;
	float ber;

	for (int i = 0; i < f->voice_n; i++) {
		errs += f->voice[i].errs;
		bits += f->voice[i].kind == YSF_VOICE_AMBE49 ? 81 : f->voice[i].kind == YSF_VOICE_IMBE88 ? 137 : 0;
	}
	ber = 100.0f * (float)errs / (float)bits;
	G.st.ber = G.over_frames == 0 ? ber : G.st.ber + 0.2f * (ber - G.st.ber);
	if (h->fi == YSF_FI_HEADER || h->fi == YSF_FI_COMM) {
		snprintf(G.st.mode, sizeof(G.st.mode), "%s", ysf_mode_name(h));
		G.st.voice = h->dt != YSF_DT_DATA;
	}
	G.st.dgid = h->dgid;
	G.st.voip = h->voip;
	call_from(G.st.src, G.rx.src);
	call_from(G.st.dst, G.rx.dst);
	call_from(G.st.down, G.rx.down);
	call_from(G.st.up, G.rx.up);
}

static void show_quality(const struct ysf_demod_frame *f)
{
	const float k = G.over_frames == 0 ? 1.0f : 0.2f;

	if (f->dev_hz <= 0.0f) {
		G.st.dev_hz = G.st.err_pct = 0.0f;
		G.st.inverted = false;
		return;
	}
	G.st.dev_hz += k * (f->dev_hz - G.st.dev_hz);
	G.st.err_pct += k * (100.0f * f->raw_err - G.st.err_pct);
	G.st.inverted = f->inverted;
}

static bool on_frame(const struct ysf_demod_frame *f, void *ud)
{
	struct ysf_frame o;

	(void)ud;
	if (f->first) {
		over_end();
		ysf_frame_reset(&G.rx);
	}
	if (!ysf_frame_decode(&G.rx, f->sym, &o))
		return false;
	if (!G.over) {
		if (G.rx.fich.fi == YSF_FI_TERM)
			return false;		/* only the end of one caught */
		over_begin();
	}
	show_over(&o);
	show_quality(f);
	G.over_frames++;
	heard_follow();
	// Neither its sync nor its FICH: the signal went without an end, no noise spoken
	if (o.voice_n > 0 && (f->sure || o.fich_ok) && c4fm_has_voice()) {
		// Nothing queued: the first speech, or it ran dry
		if (atomic_load(&G.spk_r) == atomic_load(&G.spk_w)) {
			spk_put(NULL, C_CUSHION_MS * C_OUT_RATE / 1000);
			G.dry++;
		}
		for (int i = 0; i < o.voice_n; i++)
			speech_frame(&o.voice[i]);
	}
	if (G.rx.fich.fi == YSF_FI_TERM) {
		over_end();
		return false;
	}
	return true;
}

int c4fm_heard_count(void)
{
	return G_HEARD.n;
}

bool c4fm_heard_get(int i, struct c4fm_heard *out)
{
	if (i < 0 || i >= G_HEARD.n)
		return false;
	*out = G_HEARD.e[i];
	return true;
}

void c4fm_heard_clear(void)
{
	G_HEARD.n = 0;
	G.entry = 0;
	heard_changed();
}

//
// Public
//

// Its end: the file complete
static void rec_end(int64_t now)
{
	char t[240];
	bool ok = false;

	if (G_REC.seconds == 0)
		return;
	if (G_REC.rate != 0) {
		snprintf(t, sizeof(t), "codec 0x%02x, %.2f s of audio in %.2f s, sync at%s", G_CODEC,
			(double)G_REC.w.frames / (double)G_REC.rate, (double)(now - G_REC.from) / 1000.0, G_REC.syncs[0] != '\0' ? G_REC.syncs : " -");
		ok = wav_out_close(&G_REC.w, t);
	}
	G_REC.seconds = 0;
	if (ok)
		say("C4FM: recorded, %s", t);
	else
		say("C4FM: nothing recorded");
}

static void rec_feed(const float *rx, size_t n, uint32_t rate, int64_t now)
{
	size_t len;

	if (G_REC.seconds == 0)
		return;
	if (G_REC.rate == 0 && n > 0 && rate > 0) {
		if (!wav_out_open(&G_REC.w, G_REC.path, rate)) {
			rec_end(now);
			return;
		}
		G_REC.rate = rate;
		G_REC.from = now;
	}
	if (now - G_REC.from >= (int64_t)G_REC.seconds * 1000 + C_REC_LATE_MS || (n > 0 && rate != G_REC.rate)) {
		rec_end(now);
		return;
	}
	if (n == 0)
		return;
	if (G.st.sync != G_REC.sync) {		/* as it was before this audio */
		G_REC.sync = G.st.sync;
		len = strlen(G_REC.syncs);
		snprintf(G_REC.syncs + len, sizeof(G_REC.syncs) - len, G_REC.sync ? " %.1f-" : "%.1f", (double)G_REC.w.frames / (double)rate);
	}
	wav_out_write(&G_REC.w, rx, n);
	if (G_REC.w.frames >= (uint32_t)G_REC.seconds * rate)
		rec_end(now);
}

bool c4fm_record(const char *path, int seconds)
{
	if (!G.st.running || G_REC.seconds != 0 || seconds <= 0 || path == NULL || strlen(path) >= sizeof(G_REC.path))
		return false;
	memset(&G_REC, 0, sizeof(G_REC));
	snprintf(G_REC.path, sizeof(G_REC.path), "%s", path);
	G_REC.seconds = seconds;
	G_REC.from = clock_mono_ms();
	return true;
}

void c4fm_init(const struct c4fm_host *host)
{
	G_HOST = *host;
}

int c4fm_start(int rx)
{
	c4fm_stop();
	memset(&G.st, 0, sizeof(G.st));
	if (G.demod == NULL)
		G.demod = ysf_demod_new();
	if (G.demod == NULL || resampler_init(&G.out, C_SPEECH_RATE, C_OUT_RATE, 1) != 0)
		return -1;
	ysf_demod_reset(G.demod);
	ysf_frame_reset(&G.rx);
	G.st.running = true;
	G.st.rx = rx == 1 ? 1 : 0;
	G.in_rate = 0;
	G.sq = 0.0;
	G.sq_n = 0;
	G.audio_ms = 0;
	G.spk_phase = 0.0;
	atomic_store(&G.spk_r, 0);
	atomic_store(&G.spk_w, 0);
	if (c4fm_has_voice() && G_HOST.audio_hook != NULL)
		G_HOST.audio_hook(true, G_HOST.ud);
	say("C4FM: receiving on %s%s", G.st.rx == 0 ? "MAIN" : "SUB", c4fm_has_voice() ? "" : " (no speech: built without the vocoder)");
	return 0;
}

void c4fm_stop(void)
{
	if (!G.st.running)
		return;
	rec_end(clock_mono_ms());
	over_end();
	mute(false);
	if (c4fm_has_voice() && G_HOST.audio_hook != NULL)
		G_HOST.audio_hook(false, G_HOST.ud);
	G.st.running = false;
	G.st.audio = false;
	say("C4FM: off");
}

void c4fm_shutdown(void)
{
	c4fm_stop();
	ysf_demod_free(G.demod);
	G.demod = NULL;
}

static void level(const float *in, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		G.sq += (double)(in[i] * in[i]);
		if (++G.sq_n == C_RMS_N) {
			G.st.level_db = (float)(10.0 * log10(G.sq / C_RMS_N + 1e-12));
			G.sq = 0.0;
			G.sq_n = 0;
		}
	}
}

void c4fm_feed(const float *rx, size_t n, uint32_t rate, int af)
{
	const int64_t now = clock_mono_ms();

	if (!G.st.running)
		return;
	atomic_store_explicit(&G.gain, af < 0 ? 0 : af > 255 ? 255 : af, memory_order_relaxed);
	rec_feed(rx, rate == 0 ? 0 : n, rate, now);
	if (n == 0 || rate == 0) {
		if (now - G.audio_ms >= C_QUIET_MS) {
			G.st.audio = false;
			if (G.over || ysf_demod_locked(G.demod)) {
				over_end();
				ysf_demod_reset(G.demod);
			}
			if (G.st.is_if)
				mute(false);
			G.st.is_if = false;
		}
		return;
	}
	G.audio_ms = now;
	G.st.audio = true;
	if (rate != G.in_rate) {
		over_end();
		ysf_demod_reset(G.demod);
		if (rate != YSF_RATE && resampler_init(&G.in, rate, YSF_RATE, 1) != 0)
			return;
		G.in_rate = rate;
	}
	for (size_t at = 0; at < n; at += C_CHUNK) {
		const size_t m = n - at < C_CHUNK ? n - at : C_CHUNK;
		float up[C_CHUNK * 6 + 64];

		level(rx + at, m);
		if (rate == YSF_RATE)
			ysf_demod_push(G.demod, rx + at, m, on_frame, NULL);
		else
			ysf_demod_push(G.demod, up, resampler_process(&G.in, rx + at, m, up, sizeof(up) / sizeof(up[0])),
				on_frame, NULL);
	}
	if (G.over && !ysf_demod_locked(G.demod))
		over_end();
	// The IF is no sound to listen to, C4FM or not
	G.st.is_if = ysf_demod_is_if(G.demod);
	mute(G.over || G.st.is_if);
}

void c4fm_set_codec(uint8_t codec)
{
	G_CODEC = codec;
	G.st.opus = codec == AUDIO_CODEC_OPUS_1 || codec == AUDIO_CODEC_OPUS_2;
}

void c4fm_get(struct c4fm_status *out)
{
	*out = G.st;
	out->heard_seq = G_HEARD.seq;
	out->rec_s = G_REC.seconds == 0 ? 0 : G_REC.rate == 0 ? G_REC.seconds :
		G_REC.seconds - (int)(G_REC.w.frames / G_REC.rate);
}

bool c4fm_mode_warning(const char *mode, char *out, size_t n)
{
	if (n > 0)
		out[0] = '\0';
	if (mode == NULL || mode[0] == '\0' || strncmp(mode, "FM", 2) == 0)
		return false;
	snprintf(out, n, "needs FM, the receiver is in %s", mode);
	return true;
}
