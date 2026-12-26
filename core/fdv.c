// SPDX-License-Identifier: GPL-3.0-or-later
//
// FreeDV RADE receive and transmit (core addition 91). See fdv.h.
//

#include "core/fdv.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>


// The call sign RADE transmit sends (both builds keep it, for the settings)
static char G_CALL[16];

void fdv_set_callsign(const char *call)
{
	size_t n = 0;

	for (size_t i = 0; call != NULL && call[i] != '\0' && n + 1 < sizeof(G_CALL); i++)
		if (call[i] > ' ' && call[i] < 0x7f)
			G_CALL[n++] = (char)(call[i] >= 'a' && call[i] <= 'z' ? call[i] - 'a' + 'A' : call[i]);
	G_CALL[n] = '\0';
}

const char *fdv_callsign(void)
{
	return G_CALL;
}

// See fdv.h: USB (USB-D) always fine, LSB only for V1, the rest never
bool fdv_mode_warning(bool v2, const char *mode, char *out, size_t n)
{
	if (n > 0)
		out[0] = '\0';
	if (mode == NULL || mode[0] == '\0' || strncmp(mode, "USB", 3) == 0)
		return false;
	if (strncmp(mode, "LSB", 3) == 0) {
		if (!v2)
			return false;
		snprintf(out, n, "%s: RADE V2 is USB", mode);
		return true;
	}
	snprintf(out, n, "%s: RADE needs USB", mode);
	return true;
}

#define C_SILENT_DB	-80.0f	/* under this the audio is silence: LAN audio noise is far above */

enum fdv_search fdv_search_state(const struct fdv_status *st)
{
	if (!st->audio)
		return FDV_NO_AUDIO;
	if (st->level_db < C_SILENT_DB)
		return FDV_SILENCE;
	return st->mistune > 0 ? FDV_TUNE_HIGHER : st->mistune < 0 ? FDV_TUNE_LOWER : FDV_SEARCHING;
}

// Always 18 characters, each value in its own columns: in a monospace font
// nothing moves as they change
bool fdv_search_text(const struct fdv_status *st, char *out, size_t n)
{
	const enum fdv_search s = fdv_search_state(st);
	const double db = st->level_db < -99.0f ? -99.0 : (double)st->level_db;
	char what[24];

	if (s == FDV_NO_AUDIO || s == FDV_SILENCE) {
		snprintf(out, n, "%-18s", s == FDV_NO_AUDIO ? "no audio" : "silence (squelch?)");
		return true;
	}
	if (s == FDV_SEARCHING && st->match >= 0)
		snprintf(what, sizeof(what), "search %3d%%", st->match < 999 ? st->match : 999);
	else
		snprintf(what, sizeof(what), "%s", s == FDV_TUNE_HIGHER ? "TUNE HIGHER" : s == FDV_TUNE_LOWER ? "TUNE LOWER" : "search");
	snprintf(out, n, "%-11s%4.0f dB", what, db);
	return s != FDV_SEARCHING;
}

// What the host gives (fdv_init); a NULL function is left out
static struct fdv_host G_HOST;

void fdv_init(const struct fdv_host *host)
{
	if (host != NULL)
		G_HOST = *host;
}

static void fdv_log(const char *fmt, ...) __attribute__((format(printf, 1, 2), unused));

static void fdv_log(const char *fmt, ...)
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

#ifndef FDV_RADE

void fdv_tx_arm(bool on)
{
	(void)on;
}

bool fdv_tx_armed(void)
{
	return false;
}

int fdv_tx_key(bool on)
{
	(void)on;
	return -1;
}

bool fdv_available(void)
{
	return false;
}

int fdv_start(int rx, bool v2)
{
	(void)rx;
	(void)v2;
	return -1;
}

void fdv_stop(void)
{
}

void fdv_feed(const float *rx, size_t n, uint32_t rate, int af)
{
	(void)rx;
	(void)n;
	(void)rate;
	(void)af;
}

void fdv_get(struct fdv_status *out)
{
	memset(out, 0, sizeof(*out));
	snprintf(out->note, sizeof(out->note), "built without RADE");
}

void fdv_audio_mix(float *stereo, size_t frames, uint32_t rate)
{
	(void)stereo;
	(void)frames;
	(void)rate;
}

void fdv_audio_capture(float *mono, size_t n, uint32_t rate)
{
	(void)mono;
	(void)n;
	(void)rate;
}

void fdv_shutdown(void)
{
}
void fdv_set_tx_latency(int ms)
{
	(void)ms;
}


#else

#include <math.h>
#include <pthread.h>
#include <time.h>
#include <stdlib.h>

#include <stdatomic.h>

#include "core/udp_socket.h"	/* clock_mono_ms */
#include <rade/rade_api.h>
#include <rade/rade_speech.h>
#include <rade/rade_text.h>

// RADE V1's reliable text (freedv-backend v1.0.1, built with its names given _v1 by
// tools/rade-build.sh: the same names as V2's otherwise): the call sign in the end-of-over
rade_text_t rade_text_create_v1(void);
void rade_text_destroy_v1(rade_text_t ptr);
void rade_text_set_rx_callback_v1(rade_text_t ptr, on_text_rx_t text_rx_fn, void *state);
void rade_text_rx_v1(rade_text_t ptr, float *syms, int symSize);
void rade_text_generate_tx_string_v1(rade_text_t ptr, const char *str, int strlength, float *syms, int symSize);

#define C_PI		3.14159265358979323846
#define C_V2_BW		(1.2f * 62.5f * 13.0f)		/* rade_c: the V2 receive filter, 14 carriers */
#define C_RATE		RADE_MODEM_SAMPLE_RATE		/* 8000: the modem's */
#define C_RING		(C_RATE * 4)			/* 4 s of modem audio queued for the worker */
#define C_TAPS_PER	15				/* FIR taps per decimation step */
#define C_TAPS_MAX	(C_TAPS_PER * 6 + 1)		/* 48 kHz: 6 */
#define C_OUT_RATE	48000
#define C_SPK		(C_OUT_RATE / 2)		/* 500 ms of speech for the playback mix; more is dropped */
// The host gives +-1.0 at full scale; rade_rx takes int16 * 2 / RADE_INT16_SCALE for a real
// (not IQ) signal (rade_rx_wav.c), i.e. 4.0 at full scale. Its AGC (V2) does the rest
#define C_IN_GAIN	(2.0f * 32768.0f / RADE_INT16_SCALE)

// Transmit (2026-12-24)
#define C_MIC		48000		/* mic samples queued for the worker: 1 s at 48 kHz */
#define C_MOD		96000		/* modem samples queued for the capture callback: 2 s */
#define C_FIR_MAX	(C_TAPS_PER * 6 + 1)
#define C_TX_DRAIN_MS	1500		/* the end of over not gone in this long: PTT off all the same */
#define C_TX_TAIL_MS	200		/* PTT kept this long over the rig's audio buffer (network, Wi-Fi) */
#define C_TX_KEY_MS	1500		/* PTT not on this long after keying (refused, dropped): off */
// rade_tx gives +-1.0 nominal, RADE_INT16_SCALE of int16 full scale: 0.5 of the float's
#define C_OUT_GAIN	(RADE_INT16_SCALE / 32768.0f)

enum { C_TX_OFF, C_TX_ON, C_TX_EOO, C_TX_DRAIN };

// The host's PTT: refused when it has none
static int host_ptt(bool on)
{
	return G_HOST.ptt != NULL ? G_HOST.ptt(on, G_HOST.ud) : -1;
}

static bool host_ptt_state(void)
{
	return G_HOST.ptt_state != NULL && G_HOST.ptt_state(G_HOST.ud);
}

// A FIR filter: windowed-sinc low pass, a sample in, a sample out
struct fir {
	int n;
	float taps[C_FIR_MAX];
	float hist[C_FIR_MAX];
	int pos;
};

static struct {
	pthread_mutex_t lock;
	pthread_cond_t cond;
	pthread_t worker;
	bool worker_on;
	bool stop;
	bool inited;			/* rade_initialize() done */

	// Settings and state for fdv_get (under lock)
	struct fdv_status st;

	// Modem audio, main loop -> worker (under lock)
	float ring[C_RING];
	size_t head;
	size_t count;
	int64_t rx_ms;			/* the modem last had audio then */

	// Decimation to 8 kHz (main loop only)
	uint32_t in_rate;
	int dec;			/* in_rate / 8000 */
	int ntaps;
	float taps[C_TAPS_MAX];
	float hist[C_TAPS_MAX];
	int hpos;
	int phase;

	// Output; FDV_DUMP=file: the decoded speech also there (raw, 16-bit, 16 kHz)
	FILE *dump;

	// Speech to the playback (addition 88 mix): worker writes, the audio callback reads
	float spk[C_SPK];
	_Atomic size_t spk_w;		/* samples written, ever */
	_Atomic size_t spk_r;		/* samples read, ever */
	double spk_phase;		/* audio callback only: 48 kHz to the device rate */
	_Atomic int gain;		/* the receiver's AF 0-255, 0 muted (main loop sets)*/

	//
	// Transmit (2026-12-24): the capture callback (addition 89 filter) hands the mic to the
	// worker and takes the modem audio back, both through lock-free rings
	//
	_Atomic int tx;			/* C_TX_* */
	bool tx_armed;			/* main loop: TX RADE */
	int64_t tx_key_ms;		/* main loop: keyed then */
	int64_t tx_eoo_ms;		/* main loop: TRANSMIT off then */
	int64_t tx_out_ms;		/* main loop: the end of over handed over then, 0 not yet */
	int tx_latency;			/* main loop: ms the rig buffers the TX audio (fdv_set_tx_latency) */
	bool tx_again;			/* main loop: keyed again before the last over was out */
	_Atomic bool tx_fresh;		/* a new over: the worker begins anew */
	_Atomic uint32_t cap_rate;	/* the capture rate the filter saw */
	float mic[C_MIC];
	_Atomic size_t mic_w;
	_Atomic size_t mic_r;
	float mod[C_MOD];
	_Atomic size_t mod_w;
	_Atomic size_t mod_r;
	_Atomic bool mod_go;		/* the modem audio started: a cushion built up first, so it never runs dry */
} G ={ .lock = PTHREAD_MUTEX_INITIALIZER, .cond = PTHREAD_COND_INITIALIZER };

//
// Decimation: a windowed-sinc low pass at 3.6 kHz, every dec-th output kept
//

static bool dec_setup(uint32_t rate)
{
	const int d = rate % C_RATE == 0 ? (int)(rate / C_RATE) : 0;

	G.in_rate = rate;
	G.dec = d;
	if (d < 1 || d > 6)
		return false;
	G.ntaps = C_TAPS_PER * d + 1;
	for (int i = 0; i < G.ntaps; i++) {
		const double m = (double)i - (double)(G.ntaps - 1) / 2.0;
		const double fc = 3600.0 / (double)rate;		/* cycles a sample */
		const double sinc = m == 0.0 ? 2.0 * fc : sin(2.0 * C_PI * fc * m) / (C_PI * m);
		const double w = 0.42 - 0.5 * cos(2.0 * C_PI * i / (G.ntaps - 1)) + 0.08 * cos(4.0 * C_PI * i / (G.ntaps - 1));

		G.taps[i] = (float)(sinc * w);
	}
	memset(G.hist, 0, sizeof(G.hist));
	G.hpos = 0;
	G.phase = 0;
	return true;
}

#define C_DEC_CHUNK	4096	/* input samples taken at a time */

// The pass's samples down to 8 kHz, into the ring
static void dec_push_chunk(const float *in, size_t n);

static void dec_push(const float *in, size_t n)
{
	for (size_t i = 0; i < n; i += C_DEC_CHUNK)
		dec_push_chunk(in + i, n - i < C_DEC_CHUNK ? n - i : C_DEC_CHUNK);
}

static void dec_push_chunk(const float *in, size_t n)
{
	float out[C_DEC_CHUNK];
	size_t m = 0;

	for (size_t i = 0; i < n; i++) {
		G.hist[G.hpos] = in[i];
		G.hpos = (G.hpos + 1) % G.ntaps;
		if (++G.phase < G.dec)
			continue;
		G.phase = 0;
		{
			float acc = 0.0f;

			for (int k = 0; k < G.ntaps; k++)
				acc += G.taps[k] * G.hist[(G.hpos + k) % G.ntaps];
			out[m++] = acc * C_IN_GAIN;
		}
	}
	pthread_mutex_lock(&G.lock);
	for (size_t i = 0; i < m; i++) {
		G.ring[(G.head + G.count) % C_RING] = out[i];
		if (G.count < C_RING)
			G.count++;
		else
			G.head = (G.head + 1) % C_RING;		/* the worker fell behind: the oldest go */
	}
	pthread_cond_signal(&G.cond);
	pthread_mutex_unlock(&G.lock);
}

//
// Worker: the RADE receiver, the vocoder, bandwidth expansion, out
//

// One 10 ms frame of 16 kHz speech to the output, at 48 kHz
static void speech_out(rade_bwe *bwe, const float *pcm16k)
{
	int16_t in[RADE_SPEECH_FRAME_SAMPLES];
	int16_t out[RADE_SPEECH_FRAME_SAMPLES * RADE_BWE_OUTPUT_PER_INPUT];
	int n = 0;

	for (int i = 0; i < RADE_SPEECH_FRAME_SAMPLES; i++) {
		float v = pcm16k[i] * 32768.0f;

		v = v > 32767.0f ? 32767.0f : v < -32767.0f ? -32767.0f : v;
		in[i] = (int16_t)lrintf(v);
	}
	if (G.dump != NULL)
		fwrite(in, sizeof(in[0]), RADE_SPEECH_FRAME_SAMPLES, G.dump);
	if (bwe != NULL)
		n = rade_bwe_process(bwe, in, RADE_SPEECH_FRAME_SAMPLES, out);
	if (n <= 0) {	/* no bandwidth expansion: each sample three times, a plain lift to 48 kHz */
		for (int i = 0; i < RADE_SPEECH_FRAME_SAMPLES; i++)
			out[3 * i] = out[3 * i + 1] = out[3 * i + 2] = in[i];
		n = RADE_SPEECH_FRAME_SAMPLES * 3;
	}
	// Into the ring for the playback mix, at the receiver's AF; dropped when it is full
	{
		const size_t w = atomic_load_explicit(&G.spk_w, memory_order_relaxed);
		const size_t r = atomic_load_explicit(&G.spk_r, memory_order_acquire);
		const float g = (float)atomic_load_explicit(&G.gain, memory_order_relaxed) / (255.0f * 32768.0f);

		if (C_SPK - (w - r) >= (size_t)n) {
			for (int i = 0; i < n; i++)
				G.spk[(w + (size_t)i) % C_SPK] = (float)out[i] * g;
			atomic_store_explicit(&G.spk_w, w + (size_t)n, memory_order_release);
		}
	}
}

//
// Transmit (2026-12-24)
//

static void fir_design(struct fir *f, int n, double fc, float gain)
{
	f->n = n < C_FIR_MAX ? n : C_FIR_MAX;
	for (int i = 0; i < f->n; i++) {
		const double m = (double)i - (double)(f->n - 1) / 2.0;
		const double sinc = m == 0.0 ? 2.0 * fc : sin(2.0 * C_PI * fc * m) / (C_PI * m);
		const double w = 0.42 - 0.5 * cos(2.0 * C_PI * i / (f->n - 1)) + 0.08 * cos(4.0 * C_PI * i / (f->n - 1));

		f->taps[i] = (float)(sinc * w) * gain;
	}
	memset(f->hist, 0, sizeof(f->hist));
	f->pos = 0;
}

static float fir_step(struct fir *f, float x)
{
	float acc = 0.0f;

	f->hist[f->pos] = x;
	f->pos = (f->pos + 1) % f->n;
	for (int k = 0; k < f->n; k++)
		acc += f->taps[k] * f->hist[(f->pos + k) % f->n];
	return acc;
}

// The capture callback (the host's, e.g. addition 89's filter): while transmitting RADE the mic goes to
// the worker and the modem audio takes its place (silence until the first frame is out)
void fdv_audio_capture(float *mono, size_t n, uint32_t rate)
{
	const int st = atomic_load_explicit(&G.tx, memory_order_acquire);

	atomic_store_explicit(&G.cap_rate, rate, memory_order_relaxed);
	if (st == C_TX_OFF)
		return;
	if (st == C_TX_ON) {
		size_t w = atomic_load_explicit(&G.mic_w, memory_order_relaxed);
		const size_t r = atomic_load_explicit(&G.mic_r, memory_order_acquire);

		for (size_t i = 0; i < n && w - r < C_MIC; i++, w++)
			G.mic[w % C_MIC] = mono[i];
		atomic_store_explicit(&G.mic_w, w, memory_order_release);
	}
	{
		const size_t w = atomic_load_explicit(&G.mod_w, memory_order_acquire);
		size_t r = atomic_load_explicit(&G.mod_r, memory_order_relaxed);

		// A quarter second built up before the first sample goes: the worker makes a whole
		// RADE frame at a time (V1 120 ms) once its microphone audio is in, so taken as it
		// came the ring ran dry before each frame and the gaps broke the modem's symbols
		if (!atomic_load_explicit(&G.mod_go, memory_order_relaxed)) {
			if (w - r < (size_t)(rate / 4) && st == C_TX_ON) {
				memset(mono, 0, n * sizeof(*mono));
				return;
			}
			atomic_store_explicit(&G.mod_go, true, memory_order_relaxed);
		}
		for (size_t i = 0; i < n; i++)
			mono[i] = r < w ? G.mod[r++ % C_MOD] : 0.0f;
		atomic_store_explicit(&G.mod_r, r, memory_order_release);
	}
}

// The worker's transmit state
struct tx_work {
	bool begun;
	int dec;			/* capture rate / 16 kHz */
	int up;				/* capture rate / 8 kHz */
	int dph;
	struct fir down;		/* the mic to 16 kHz */
	struct fir upf;			/* the modem to the capture rate */
	int16_t pcm[RADE_SPEECH_FRAME_SAMPLES];
	int pcm_n;
	float *feat;
	int feat_n;
	RADE_COMP *out;
	float *eoo_syms;		/* V1: the call sign in the end-of-over */
	bool text;			/* a call sign to send */
	FILE *dump;			/* FDV_DUMP_TX=file: the speech the encoder gets (raw, 16-bit, 16 kHz) */
};

// Modem samples (8 kHz) up to the capture rate, into the ring for the capture callback
static void mod_push(struct tx_work *t, const RADE_COMP *s, int n)
{
	size_t w = atomic_load_explicit(&G.mod_w, memory_order_relaxed);
	const size_t r = atomic_load_explicit(&G.mod_r, memory_order_acquire);

	for (int i = 0; i < n; i++)
		for (int k = 0; k < t->up; k++) {
			const float y = fir_step(&t->upf, k == 0 ? s[i].real * C_OUT_GAIN : 0.0f);

			if (w - r < C_MOD)
				G.mod[w++ % C_MOD] = y;
		}
	atomic_store_explicit(&G.mod_w, w, memory_order_release);
}

static void tx_nap(void)
{
	const struct timespec ts = { 0, 5 * 1000 * 1000 };

	nanosleep(&ts, NULL);
}

// One pass of the worker while transmitting; false when it cannot (the note says why)
static bool tx_step(struct rade *r, rade_speech_enc *enc, rade_text_t text, bool v2, int n_eoo, int nfeat,
		struct tx_work *t)
{
	const int st = atomic_load_explicit(&G.tx, memory_order_acquire);

	if (atomic_exchange(&G.tx_fresh, false))
		t->begun = false;
	if (!t->begun) {
		const uint32_t rate = atomic_load_explicit(&G.cap_rate, memory_order_relaxed);

		if (rate == 0 || rate % 16000 != 0 || rate > 48000 || enc == NULL || t->feat == NULL || t->out == NULL) {
			pthread_mutex_lock(&G.lock);
			snprintf(G.st.note_tx, sizeof(G.st.note_tx), rate == 0 ? "no microphone audio" :
				"microphone at %u Hz: no 16 kHz multiple", (unsigned int)rate);
			pthread_mutex_unlock(&G.lock);
			return false;
		}
		t->dec = (int)(rate / 16000);
		t->up = (int)(rate / 8000);
		fir_design(&t->down, C_TAPS_PER * t->dec + 1, 7000.0 / (double)rate, 1.0f);
		fir_design(&t->upf, C_TAPS_PER * t->up + 1, 3800.0 / (double)rate, (float)t->up);
		t->dph = 0;
		t->pcm_n = 0;
		t->feat_n = 0;
		rade_speech_enc_reset(enc);
		{
			const char *path = getenv("FDV_DUMP_TX");

			if (t->dump != NULL)
				fclose(t->dump);
			t->dump = path != NULL && path[0] != '\0' ? fopen(path, "ab") : NULL;
		}
		t->text = G_CALL[0] != '\0' && text != NULL;
		if (t->text && v2) {
			rade_text_generate_tx_string(text, G_CALL, (int)strlen(G_CALL));
		} else if (t->text && n_eoo > 0 && t->eoo_syms != NULL) {
			rade_text_generate_tx_string_v1(text, G_CALL, (int)strlen(G_CALL), t->eoo_syms, n_eoo);
			rade_tx_set_eoo_bits(r, t->eoo_syms);
		}
		pthread_mutex_lock(&G.lock);
		G.count = 0;		/* what was received before keying goes */
		G.st.sync = false;
		pthread_mutex_unlock(&G.lock);
		t->begun = true;
	}

	if (st == C_TX_ON) {
		const size_t w = atomic_load_explicit(&G.mic_w, memory_order_acquire);
		size_t rd = atomic_load_explicit(&G.mic_r, memory_order_relaxed);

		if (rd == w) {
			tx_nap();
			return true;
		}
		for (; rd < w; rd++) {
			const float y = fir_step(&t->down, G.mic[rd % C_MIC]);
			float v;

			if (++t->dph < t->dec)
				continue;
			t->dph = 0;
			v = y * 32768.0f;
			t->pcm[t->pcm_n++] = (int16_t)lrintf(v > 32767.0f ? 32767.0f : v < -32767.0f ? -32767.0f : v);
			if (t->pcm_n < RADE_SPEECH_FRAME_SAMPLES)
				continue;
			t->pcm_n = 0;
			if (t->dump != NULL)
				fwrite(t->pcm, sizeof(t->pcm[0]), RADE_SPEECH_FRAME_SAMPLES, t->dump);
			rade_speech_enc_frame(enc, t->pcm, t->feat + t->feat_n);
			t->feat_n += RADE_SPEECH_NB_FEATURES;
			if (t->feat_n < nfeat)
				continue;
			t->feat_n = 0;
			if (t->text && v2)
				rade_tx_set_data_symbol(r, rade_text_tx_next_symbol(text));	/* one bit a frame */
			mod_push(t, t->out, rade_tx(r, t->out, t->feat));
		}
		atomic_store_explicit(&G.mic_r, rd, memory_order_release);
	} else if (st == C_TX_EOO) {
		mod_push(t, t->out, rade_tx_eoo(r, t->out));	/* the end of over, then PTT off (main loop) */
		atomic_store_explicit(&G.tx, C_TX_DRAIN, memory_order_release);
	} else {
		tx_nap();
	}
	return true;
}

// A call sign decoded (the text's callback, on the worker thread, which holds no lock then)
static void on_text(rade_text_t rt, const char *txt, int length, void *state)
{
	char call[sizeof(G.st.callsign)];
	size_t n = 0;

	(void)rt;
	(void)state;
	for (int i = 0; i < length && n + 1 < sizeof(call); i++)
		if (txt[i] > ' ' && txt[i] < 0x7f)	/* printable, no spaces */
			call[n++] = txt[i];
	call[n] = '\0';
	if (n == 0)
		return;
	pthread_mutex_lock(&G.lock);
	snprintf(G.st.callsign, sizeof(G.st.callsign), "%s", call);
	G.st.calls++;
	pthread_mutex_unlock(&G.lock);
	fdv_log("FreeDV: heard %s", call);
}

// The V2 detector as a share of its threshold (2026-12-25), so it shows the search at work.
// rade_get_stats gives it while searching too, as an SNR: turned back here into the
// correlation rade_c compares with TSIG. Its constants (rade_rx_v2.c of 2.0.0, the version
// tools/rade-build.sh pins); measured: noise 35-60 %, RADE at -5 dB SNR and up over 100 %
static float match_of(struct rade *r)
{
	struct rade_stats s;
	float q;

	rade_get_stats(r, &s);
	q = powf(10.0f, ((s.snr_est - 3.33253932f) / 1.24392558f + 10.0f * log10f(3000.0f / C_V2_BW)) / 10.0f);
	return 100.0f * q / (1.0f + q) / 0.38f;
}

static void *worker_main(void *arg)
{
	struct rade *r = arg;
	rade_speech_dec *dec = rade_speech_dec_open();
	rade_bwe *bwe = rade_bwe_open();
	const int nin_max = rade_nin_max(r);
	const int nfeat = rade_n_features_in_out(r);
	const int n_eoo = rade_n_eoo_bits(r);		/* V1; 0 for V2 */
	const bool v2 = n_eoo == 0;
	RADE_COMP *rx = calloc((size_t)nin_max, sizeof(*rx));
	float *feat = calloc((size_t)nfeat, sizeof(*feat));
	float *eoo = calloc((size_t)(n_eoo > 0 ? n_eoo : 1), sizeof(*eoo));	/* rade_rx writes V1's bits there */
	// The call sign (2026-12-24): FreeDV's reliable text, V2 streamed in the data symbols,
	// V1 in the end-of-over frame
	rade_text_t text = v2 ? rade_text_create() : rade_text_create_v1();
	bool was_sync = false;
	// Transmit (2026-12-24): the same RADE context (rade_c has one), receiving paused meanwhile
	rade_speech_enc *enc = rade_speech_enc_open();
	const int n_out_max = rade_n_tx_out(r) > rade_n_tx_eoo_out(r) ? rade_n_tx_out(r) : rade_n_tx_eoo_out(r);
	struct tx_work tw;
	// The search, over a second: level and the best match
	float sq = 0.0f;
	float best = 0.0f;
	int sq_n = 0;

	memset(&tw, 0, sizeof(tw));
	tw.feat = calloc((size_t)nfeat, sizeof(float));
	tw.out = calloc((size_t)n_out_max, sizeof(RADE_COMP));
	tw.eoo_syms = n_eoo > 0 ? calloc((size_t)n_eoo, sizeof(float)) : NULL;
	if (text != NULL) {
		if (v2)
			rade_text_set_rx_callback(text, on_text, NULL);
		else
			rade_text_set_rx_callback_v1(text, on_text, NULL);
	}

	for (;;) {
		const int nin = rade_nin(r);
		int has_eoo = 0;
		int n_out;
		bool sync;

		pthread_mutex_lock(&G.lock);
		while (!G.stop && G.count < (size_t)nin && atomic_load(&G.tx) == C_TX_OFF)
			pthread_cond_wait(&G.cond, &G.lock);
		if (G.stop || rx == NULL || feat == NULL || dec == NULL) {
			pthread_mutex_unlock(&G.lock);
			break;
		}
		if (atomic_load(&G.tx) != C_TX_OFF) {
			pthread_mutex_unlock(&G.lock);
			if (!tx_step(r, enc, text, v2, n_eoo, nfeat, &tw))
				atomic_store(&G.tx, C_TX_DRAIN);	/* cannot: PTT off at once (main loop) */
			continue;
		}
		if (tw.begun) {		/* back from transmitting: receive afresh */
			tw.begun = false;
			if (tw.dump != NULL) {
				fclose(tw.dump);
				tw.dump = NULL;
			}
			was_sync = false;
			if (text != NULL && v2)
				rade_text_rx_reset(text);
		}
		for (int i = 0; i < nin; i++) {
			rx[i].real = G.ring[G.head];
			rx[i].imag = 0.0f;	/* real SSB audio: the mirror falls outside the carriers */
			G.head = (G.head + 1) % C_RING;
		}
		G.count -= (size_t)nin;
		G.rx_ms = clock_mono_ms();
		pthread_mutex_unlock(&G.lock);

		n_out = rade_rx(r, feat, &has_eoo, eoo, rx);
		for (int i = 0; i < nin; i++)
			sq += rx[i].real * rx[i].real / (C_IN_GAIN * C_IN_GAIN);
		sq_n += nin;
		if (v2)
			best = fmaxf(best, match_of(r));
		sync = rade_sync(r) != 0;
		if (sync && !was_sync)
			rade_speech_dec_reset(dec);	/* a new over: the synthesizer from silence */
		if (text != NULL && v2 && n_out > 0)
			rade_text_rx_symbol(text, rade_rx_get_data_symbol(r));	/* once per frame, as freedv-backend */
		if (text != NULL && v2 && was_sync && !sync)
			rade_text_rx_reset(text);	/* the place in the sender's cycle is lost */
		if (text != NULL && !v2 && has_eoo)
			rade_text_rx_v1(text, eoo, n_eoo);
		was_sync = sync;
		// The end-of-over frame's features are no speech (freedv-backend leaves them out too)
		for (int f = 0; !has_eoo && n_out > 0 && f + RADE_SPEECH_NB_FEATURES <= n_out; f += RADE_SPEECH_NB_FEATURES) {
			float pcm[RADE_SPEECH_FRAME_SAMPLES];

			rade_speech_dec_frame(dec, feat + f, pcm);
			speech_out(bwe, pcm);
		}

		pthread_mutex_lock(&G.lock);
		G.st.sync = sync;
		if (sync) {
			G.st.snr_db = rade_snrdB_3k_est(r);
			G.st.foff_hz = rade_freq_offset(r);
		}
		G.st.mistune = G.st.v2 ? rade_mistune(r) : 0;
		if (sq_n >= C_RATE || (sq_n > 0 && G.st.level_db == 0.0f)) {	/* the first at once */
			G.st.level_db = 10.0f * log10f(sq / (float)sq_n + 1e-12f);
			G.st.match = v2 ? (int)fminf(best, 100.0f) : -1;
			sq = 0.0f;
			best = 0.0f;
			sq_n = 0;
		}
		if (has_eoo)
			G.st.eoo++;
		if (n_out > 0)
			G.st.frames += (uint32_t)(n_out / RADE_SPEECH_NB_FEATURES);
		pthread_mutex_unlock(&G.lock);
	}
	if (text != NULL) {
		if (v2)
			rade_text_destroy(text);
		else
			rade_text_destroy_v1(text);
	}
	if (enc != NULL)
		rade_speech_enc_close(enc);
	free(tw.feat);
	free(tw.out);
	free(tw.eoo_syms);
	if (tw.dump != NULL)
		fclose(tw.dump);
	free(rx);
	free(feat);
	free(eoo);
	if (bwe != NULL)
		rade_bwe_close(bwe);
	if (dec != NULL)
		rade_speech_dec_close(dec);
	rade_close(r);
	return NULL;
}

//
// Interface
//

bool fdv_available(void)
{
	return true;
}

static void note(const char *text)
{
	pthread_mutex_lock(&G.lock);
	snprintf(G.st.note, sizeof(G.st.note), "%s", text);
	pthread_mutex_unlock(&G.lock);
}

// The playback callback (the host's, e.g. addition 88's mix): the speech added to both channels of the
// playback, 48 kHz taken to the device's rate; nothing queued, nothing added
void fdv_audio_mix(float *stereo, size_t frames, uint32_t rate)
{
	const size_t w = atomic_load_explicit(&G.spk_w, memory_order_acquire);
	size_t r = atomic_load_explicit(&G.spk_r, memory_order_relaxed);
	const double step = rate > 0 ? (double)C_OUT_RATE / (double)rate : 1.0;

	for (size_t i = 0; i < frames && r < w; i++) {
		const float v = G.spk[r % C_SPK];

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

int fdv_start(int rx, bool v2)
{
	char model[] = "";	/* built-in weights */
	struct rade *r;

	fdv_stop();
	if (!G.inited) {
		rade_initialize();
		G.inited = true;
	}
	r = rade_open(model, RADE_VERBOSE_0 | (v2 ? RADE_MODE_V2 : 0));	/* as rade_rx_wav.c */
	if (r == NULL) {
		note("RADE did not start");
		return -1;
	}
	atomic_store(&G.spk_w, 0);
	atomic_store(&G.spk_r, 0);
	G.spk_phase = 0.0;
	atomic_store(&G.tx, C_TX_OFF);
	if (G_HOST.audio_hooks != NULL)
		G_HOST.audio_hooks(true, G_HOST.ud);	/* the speech out with the rig's audio; the modem in place of the mic */
	{
		const char *path = getenv("FDV_DUMP");

		G.dump = path != NULL && path[0] != '\0' ? fopen(path, "wb") : NULL;
	}

	pthread_mutex_lock(&G.lock);
	memset(&G.st, 0, sizeof(G.st));
	G.st.running = true;
	G.st.rx = rx;
	G.st.match = -1;
	G.rx_ms = clock_mono_ms();
	G.st.v2 = v2;
	G.head = 0;
	G.count = 0;
	G.stop = false;
	pthread_mutex_unlock(&G.lock);
	G.in_rate = 0;
	if (pthread_create(&G.worker, NULL, worker_main, r) != 0) {
		if (G_HOST.audio_hooks != NULL)
			G_HOST.audio_hooks(false, G_HOST.ud);
		rade_close(r);
		pthread_mutex_lock(&G.lock);
		G.st.running = false;
		pthread_mutex_unlock(&G.lock);
		note("no worker thread");
		return -1;
	}
	G.worker_on = true;
	if (G_HOST.rx_mute != NULL)
		G_HOST.rx_mute(rx, true, G_HOST.ud);	/* the modem tones not heard, the speech is */
	fdv_log("FreeDV: RADE %s receive on %s", v2 ? "V2" : "V1", rx == 0 ? "MAIN" : "SUB");
	return 0;
}

void fdv_stop(void)
{
	int rx;

	if (!G.worker_on)
		return;
	if (atomic_load(&G.tx) != C_TX_OFF) {	/* transmitting: PTT off first */
		atomic_store(&G.tx, C_TX_OFF);
		host_ptt(false);
	}
	pthread_mutex_lock(&G.lock);
	G.stop = true;
	rx = G.st.rx;
	G.st.running = false;
	G.st.sync = false;
	pthread_cond_signal(&G.cond);
	pthread_mutex_unlock(&G.lock);
	pthread_join(G.worker, NULL);
	G.worker_on = false;
	if (G.dump != NULL) {
		fclose(G.dump);
		G.dump = NULL;
	}
	if (G_HOST.audio_hooks != NULL)
		G_HOST.audio_hooks(false, G_HOST.ud);
	if (G_HOST.rx_mute != NULL)
		G_HOST.rx_mute(rx, false, G_HOST.ud);
	fdv_log("FreeDV: receive off");
}

void fdv_feed(const float *rx, size_t n, uint32_t rate, int af)
{
	if (!G.worker_on)
		return;

	// Transmit: PTT off once the end of over is out (or not out in time); keyed but PTT
	// never came or went (refused, the time-out): over
	{
		const int st = atomic_load(&G.tx);
		const int64_t now = clock_mono_ms();

		// The rig plays its LAN audio tx_latency later: PTT off as the end of over left here cut it
		// off on the air (IC-7110, 2026-12-26); the other end, not told, went on decoding noise
		// for 1.8 s (V2; a falling "heyyy"), and V1's call sign, in that frame, was lost
		if (st == C_TX_DRAIN && G.tx_out_ms == 0 &&
				(atomic_load(&G.mod_r) >= atomic_load(&G.mod_w) || now - G.tx_eoo_ms > C_TX_DRAIN_MS))
			G.tx_out_ms = now;
		if (st == C_TX_DRAIN && G.tx_out_ms != 0 && now - G.tx_out_ms >= G.tx_latency + C_TX_TAIL_MS) {
			atomic_store(&G.tx, C_TX_OFF);
			host_ptt(false);
			pthread_cond_signal(&G.cond);
			fdv_log("FreeDV: RADE transmit over");
		} else if (st == C_TX_OFF && G.tx_again) {
			G.tx_again = false;
			fdv_tx_key(true);
		} else if (st == C_TX_ON && !host_ptt_state() && now - G.tx_key_ms > C_TX_KEY_MS) {
			atomic_store(&G.tx, C_TX_OFF);
			pthread_cond_signal(&G.cond);
			fdv_log("FreeDV: RADE transmit ended, PTT dropped");
		}
	}
	// The speech at that receiver's AF and MUTE, as its own audio would be
	atomic_store_explicit(&G.gain, af < 0 ? 0 : af > 255 ? 255 : af, memory_order_relaxed);
	if (rate == 0 || rx == NULL || n == 0)
		return;
	if (rate != G.in_rate && !dec_setup(rate)) {
		char t[64];

		snprintf(t, sizeof(t), "RX audio at %u Hz: no 8 kHz multiple", (unsigned int)rate);
		note(t);
		return;
	}
	if (G.dec >= 1)
		dec_push(rx, n);
}

void fdv_get(struct fdv_status *out)
{
	int64_t rx_ms;

	pthread_mutex_lock(&G.lock);
	*out = G.st;
	rx_ms = G.rx_ms;
	pthread_mutex_unlock(&G.lock);
	out->tx_armed = G.tx_armed;
	out->tx = atomic_load(&G.tx) != C_TX_OFF;
	out->audio = out->running && clock_mono_ms() - rx_ms < 1500;
}

//
// Transmit (2026-12-24)
//

void fdv_tx_arm(bool on)
{
	G.tx_armed = on;
	if (!on && atomic_load(&G.tx) == C_TX_ON)
		fdv_tx_key(false);	/* disarmed while keyed: the over ends as usual */
}

void fdv_set_tx_latency(int ms)
{
	G.tx_latency = ms < 0 ? 0 : ms > 2000 ? 2000 : ms;
}

bool fdv_tx_armed(void)
{
	return G.tx_armed;
}

static void note_tx(const char *text)
{
	pthread_mutex_lock(&G.lock);
	snprintf(G.st.note_tx, sizeof(G.st.note_tx), "%s", text);
	pthread_mutex_unlock(&G.lock);
}

int fdv_tx_key(bool on)
{
	const int st = atomic_load(&G.tx);

	if (!on) {
		G.tx_again = false;
		if (st == C_TX_ON) {
			G.tx_eoo_ms = clock_mono_ms();
			atomic_store(&G.tx, C_TX_EOO);	/* the worker sends the end of over */
			pthread_cond_signal(&G.cond);
		}
		return 0;
	}
	if (!G.worker_on) {
		note_tx("RECEIVE first: transmit uses its RADE");
		return -1;
	}
	if (!G.tx_armed)
		return -1;
	if (st != C_TX_OFF) {
		G.tx_again = st != C_TX_ON;	/* the last over still going out: this one after it */
		return 0;
	}
	note_tx("");
	atomic_store(&G.mic_w, 0);
	atomic_store(&G.mic_r, 0);
	atomic_store(&G.mod_w, 0);
	atomic_store(&G.mod_r, 0);
	atomic_store(&G.mod_go, false);
	atomic_store(&G.tx_fresh, true);
	G.tx_out_ms = 0;
	G.tx_again = false;
	atomic_store(&G.tx, C_TX_ON);
	pthread_cond_signal(&G.cond);
	if (host_ptt(true) != 0) {	/* refused (WFM, the airband, no TX, ...): the reason is the link's */
		atomic_store(&G.tx, C_TX_OFF);
		note_tx("PTT refused");
		return -1;
	}
	G.tx_key_ms = clock_mono_ms();
	fdv_log("FreeDV: RADE %s transmit%s%s", G.st.v2 ? "V2" : "V1", G_CALL[0] != '\0' ? " as " : "",
		G_CALL);
	return 0;
}

void fdv_shutdown(void)
{
	fdv_stop();
	G.tx_armed = false;	/* an app that goes on in this process (Android) starts without it */
	if (G.inited) {
		rade_finalize();
		G.inited = false;
	}
}

#endif
