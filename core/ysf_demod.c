// SPDX-License-Identifier: GPL-3.0-or-later
//
// C4FM symbols from audio. See ysf_demod.h.
//

#include "core/ysf_demod.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "core/ysf_tx.h"

#define C_PI		3.14159265358979323846f
#define C_ROLLOFF	0.2			/* the matched filter: root raised cosine */
#define C_SPAN		8			/* symbols it spans */
#define C_TAPS		(C_SPAN * YSF_SPS + 1)
#define C_FRAME		(YSF_FRAME_SYMS * YSF_SPS)	/* samples */

// The ways the audio may come: as it was sent or through the de-emphasis of an FM receiver, and
// each with the lows cut (300 Hz: no CTCSS in the speaker) or not, or steeply; undone here, only well
// enough to find the sync: the equalizer does the rest
#define C_WAYS		6
#define C_DEEMPH_S	530e-6f			/* a pole at 300 Hz, as for speech on FM */
#define C_CUT_HZ	300.0			/* the lows cut below this... */
#define C_CUT_TO_HZ	40.0			/* ...brought back down to this */

// Finding the sync
#define C_FOUND		0.86f			/* correlation, 1 perfect */
#define C_PEAK_WAIT	6			/* samples after the best one: no better one follows */
#define C_SLIP		4			/* samples a frame may be early or late */
#define C_KEPT		0.70f			/* the sync of a following frame */
#define C_LOST		5			/* frames without it */

// The equalizer: taps half a symbol apart; the last symbols, each on its own (a steep filter rings that
// long), and all past ones through five decays (what a high-pass takes away is a decaying sum of the past);
// and the offset
#define C_EQ_HALF	7
#define C_EQ_TAPS	(2 * C_EQ_HALF + 1)
#define C_EQ_LAST	16
#define C_EQ_SLOW	5
#define C_EQ_PAST	(C_EQ_LAST + C_EQ_SLOW)
#define C_EQ_N		(C_EQ_TAPS + C_EQ_PAST + 1)
#define C_EQ_STEP	(YSF_SPS / 2)
#define C_EQ_ROUNDS	4
#define C_EQ_FROM	6			/* symbols: before these, what came earlier is still in them */
#define C_GOOD		0.35f			/* an RMS error that tells the equalizer fits */
#define C_READS		8			/* bits of the FICH wrong, of 200: this equalizer does */
#define C_MARGIN	(C_EQ_HALF * C_EQ_STEP + C_KNOWN_SHIFT)
#define C_BUF		(3 * C_FRAME)

// The known start of a frame: the sync and the FICH
#define C_KNOWN		(YSF_SYNC_SYMS + YSF_FICH_SYMS)
#define C_KNOWN_SHIFT	15			/* samples the equalizer may be early or late */
#define C_KNOWN_MAX	0.50f			/* the RMS error on the rest, worth a fit to the whole frame */
#define C_FICHS		76			/* the headers tried */
#define C_KNOWN_FAILS	4			/* in a row: from then on tried only every so many times, it takes long */

// The IF
#define C_IF_TAPS	61
#define C_IF_BLOCK	2400			/* 50 ms: where the signal is, judged that often */
#define C_IF_FULL_HZ	5000.0f			/* this deviation is 1.0 */

// What came before a frame: the past at its first symbol, and the first symbol a fit may use (where the
// past is not known, the first ones do not fit)
struct before {
	float past[C_EQ_PAST];
	int from;
};

struct ysf_demod {
	float rrc[C_TAPS];

	//
	// Input: IF or audio
	//
	bool is_if;
	float if_taps[C_IF_TAPS];
	float lo_i[C_IF_TAPS];		/* the 12 kHz IF mixed to 0 */
	float lo_q[C_IF_TAPS];
	int lo_pos;
	uint32_t mix;
	float last_i;
	float last_q;
	float p_if;			/* power around 12 kHz, and below 4 kHz or so */
	float p_af;
	float af_lp;
	int judged;

	//
	// Filtered, each way
	//
	float hist[C_TAPS];
	int hpos;
	float prev;
	double lows_b[3];		/* the lows brought back: a second-order shelf */
	double lows_a[2];
	double lows[4][2];		/* its state: two stages for each of the two */
	float buf[C_WAYS][C_BUF];
	int n;				/* samples in buf */

	//
	// Following a signal
	//
	bool locked;
	bool fresh;
	int way;			/* the sync's, to follow it */
	int start;			/* of the frame, in buf */
	int lost;
	float best;			/* looking: the best sync so far */
	int best_way;
	int best_at;
	int scan;			/* looked at up to here */
	float w[C_EQ_N];		/* the equalizer, kept from frame to frame */
	int w_way;
	int w_shift;			/* its place, from that of the sync */
	int w_home;			/* where it was found: it moves with the clocks, not with the sync */
	bool w_any;
	bool w_good;
	struct before before;		/* of the frame to come */
	bool learned;			/* the last good one: where the next signal starts */
	int learned_way;
	int learned_shift;
	float learned_w[C_EQ_N];
	int fichs;			/* the headers a frame is likely to have */
	unsigned int fails;		/* the known start tried in vain, in a row */
	int8_t fich[C_FICHS][C_KNOWN];
};

//
// Filters
//

// (s + w1)^2 over (s + w2)^2, as Butterworth pairs, bilinear: what undoes a cut below 300 Hz
static void lows_design(struct ysf_demod *d)
{
	const double k = 2.0 * YSF_RATE;
	const double w1 = 2.0 * (double)C_PI * C_CUT_HZ;
	const double w2 = 2.0 * (double)C_PI * C_CUT_TO_HZ;
	const double n0 = k * k + sqrt(2.0) * w1 * k + w1 * w1;
	const double d0 = k * k + sqrt(2.0) * w2 * k + w2 * w2;

	d->lows_b[0] = n0 / d0;
	d->lows_b[1] = 2.0 * (w1 * w1 - k * k) / d0;
	d->lows_b[2] = (k * k - sqrt(2.0) * w1 * k + w1 * w1) / d0;
	d->lows_a[0] = 2.0 * (w2 * w2 - k * k) / d0;
	d->lows_a[1] = (k * k - sqrt(2.0) * w2 * k + w2 * w2) / d0;
}

static float lows_back(struct ysf_demod *d, int which, float x)
{
	double *z = d->lows[which];
	const double y = d->lows_b[0] * (double)x + z[0];

	z[0] = d->lows_b[1] * (double)x - d->lows_a[0] * y + z[1];
	z[1] = d->lows_b[2] * (double)x - d->lows_a[1] * y;
	return (float)y;
}

static double rrc_at(double t)		/* t in symbols */
{
	const double b = C_ROLLOFF;
	const double pi = 3.14159265358979323846;

	if (fabs(t) < 1e-9)
		return 1.0 - b + 4.0 * b / pi;
	if (fabs(fabs(4.0 * b * t) - 1.0) < 1e-9)
		return b / sqrt(2.0) * ((1.0 + 2.0 / pi) * sin(pi / (4.0 * b)) + (1.0 - 2.0 / pi) * cos(pi / (4.0 * b)));
	return (sin(pi * t * (1.0 - b)) + 4.0 * b * t * cos(pi * t * (1.0 + b))) /
		(pi * t * (1.0 - 16.0 * b * b * t * t));
}

static void before_none(struct ysf_demod *d);
static void fichs_design(struct ysf_demod *d);

struct ysf_demod *ysf_demod_new(void)
{
	struct ysf_demod *d = calloc(1, sizeof(*d));
	double sum = 0.0;

	if (d == NULL)
		return NULL;
	for (int i = 0; i < C_TAPS; i++)
		sum += rrc_at((double)(i - C_TAPS / 2) / YSF_SPS);
	for (int i = 0; i < C_TAPS; i++)
		d->rrc[i] = (float)(rrc_at((double)(i - C_TAPS / 2) / YSF_SPS) / sum);

	// The IF after mixing to 0: a low pass at 6 kHz
	sum = 0.0;
	for (int i = 0; i < C_IF_TAPS; i++) {
		const double m = i - C_IF_TAPS / 2;
		const double x = 2.0 * 6000.0 / YSF_RATE;
		const double w = 0.54 + 0.46 * cos(2.0 * (double)C_PI * m / (C_IF_TAPS - 1));
		const double v = (i == C_IF_TAPS / 2 ? x : sin((double)C_PI * x * m) / ((double)C_PI * m)) * w;

		d->if_taps[i] = (float)v;
		sum += v;
	}
	for (int i = 0; i < C_IF_TAPS; i++)
		d->if_taps[i] = (float)((double)d->if_taps[i] / sum);
	lows_design(d);
	fichs_design(d);
	ysf_demod_reset(d);
	return d;
}

void ysf_demod_free(struct ysf_demod *d)
{
	free(d);
}

static void unlock(struct ysf_demod *d)
{
	d->locked = false;
	d->best = 0.0f;
	d->lost = 0;
	d->w_good = false;
	d->w_any = false;
	before_none(d);
}

void ysf_demod_reset(struct ysf_demod *d)
{
	memset(d->lo_i, 0, sizeof(d->lo_i));
	memset(d->lo_q, 0, sizeof(d->lo_q));
	memset(d->hist, 0, sizeof(d->hist));
	d->lo_pos = 0;
	d->mix = 0;
	d->last_i = d->last_q = 0.0f;
	d->p_if = d->p_af = d->af_lp = 0.0f;
	d->judged = 0;
	d->is_if = false;
	d->hpos = 0;
	d->prev = 0.0f;
	memset(d->lows, 0, sizeof(d->lows));
	d->n = 0;
	d->scan = 0;
	unlock(d);
	d->learned = false;
}

bool ysf_demod_locked(const struct ysf_demod *d)
{
	return d->locked;
}

bool ysf_demod_is_if(const struct ysf_demod *d)
{
	return d->is_if;
}

//
// The 12 kHz IF: mixed down (a quarter of the rate: 1, -j, -1, j), low pass, FM discriminator
//

static float if_demod(struct ysf_demod *d, float x)
{
	float i = 0.0f;
	float q = 0.0f;
	float re;
	float im;
	float a;

	switch (d->mix++ & 3u) {
	case 0: d->lo_i[d->lo_pos] = x; d->lo_q[d->lo_pos] = 0.0f; break;
	case 1: d->lo_i[d->lo_pos] = 0.0f; d->lo_q[d->lo_pos] = -x; break;
	case 2: d->lo_i[d->lo_pos] = -x; d->lo_q[d->lo_pos] = 0.0f; break;
	default: d->lo_i[d->lo_pos] = 0.0f; d->lo_q[d->lo_pos] = x; break;
	}
	d->lo_pos = (d->lo_pos + 1) % C_IF_TAPS;
	for (int k = 0; k < C_IF_TAPS; k++) {
		const int at = (d->lo_pos + k) % C_IF_TAPS;

		i += d->if_taps[k] * d->lo_i[at];
		q += d->if_taps[k] * d->lo_q[at];
	}
	re = i * d->last_i + q * d->last_q;
	im = q * d->last_i - i * d->last_q;
	d->last_i = i;
	d->last_q = q;
	a = re == 0.0f && im == 0.0f ? 0.0f : atan2f(im, re);
	return a * (float)YSF_RATE / (2.0f * C_PI * C_IF_FULL_HZ);
}

// IF or audio: audio has little above 6 kHz, the IF nothing below it
static void judge_input(struct ysf_demod *d, float x)
{
	d->af_lp += 0.4f * (x - d->af_lp);
	d->p_af += d->af_lp * d->af_lp;
	d->p_if += (x - d->af_lp) * (x - d->af_lp);
	if (++d->judged < C_IF_BLOCK)
		return;
	if (d->p_af + d->p_if > 1e-7f * C_IF_BLOCK) {
		const bool now = d->is_if ? d->p_if > d->p_af : d->p_if > 3.0f * d->p_af;

		if (now != d->is_if && !d->locked) {
			d->is_if = now;
			d->learned = false;
		}
	}
	d->p_af = d->p_if = 0.0f;
	d->judged = 0;
}

//
// The sync at a place: correlation with the known symbols, the offset taken out
//

static float sync_at(const float *x, float *gain, float *mid)
{
	float sum = 0.0f;
	float sq = 0.0f;
	float c = 0.0f;
	float e = 0.0f;
	float ms = 0.0f;
	float vx;

	for (int i = 0; i < YSF_SYNC_SYMS; i++) {
		const float v = x[i * YSF_SPS];
		const float s = (float)ysf_sync[i];

		sum += v;
		sq += v * v;
		c += v * s;
		e += s * s;
		ms += s;
	}
	ms /= YSF_SYNC_SYMS;
	c -= sum * ms;
	e -= ms * ms * YSF_SYNC_SYMS;
	vx = sq - sum * sum / YSF_SYNC_SYMS;
	if (gain != NULL)
		*gain = c / e;
	if (mid != NULL)
		*mid = sum / YSF_SYNC_SYMS - c / e * ms;
	return vx > 1e-12f ? c / sqrtf(vx * e) : 0.0f;
}

//
// The equalizer
//

static float slice(float y)
{
	return y >= 2.0f ? 3.0f : y >= 0.0f ? 1.0f : y >= -2.0f ? -1.0f : -3.0f;
}

static const float C_DECAY[C_EQ_SLOW] = { 0.50f, 0.75f, 0.88f, 0.95f, 0.985f };

static void past_add(float *past, float sym)
{
	for (int k = C_EQ_LAST - 1; k > 0; k--)
		past[k] = past[k - 1];
	past[0] = sym;
	for (int k = 0; k < C_EQ_SLOW; k++)
		past[C_EQ_LAST + k] = C_DECAY[k] * past[C_EQ_LAST + k] + (1.0f - C_DECAY[k]) * sym;
}

static void row_of(const float *x, int i, const float *past, float *row)
{
	for (int k = 0; k < C_EQ_TAPS; k++)
		row[k] = x[i * YSF_SPS + (k - C_EQ_HALF) * C_EQ_STEP];
	for (int k = 0; k < C_EQ_PAST; k++)
		row[C_EQ_TAPS + k] = past[k];
	row[C_EQ_N - 1] = 1.0f;
}

// The frame with the equalizer w: symbols out, the sync's known ones fed back; the RMS error
static float eq_run(const float *x, const struct before *b, const float *w, float *sym)
{
	float past[C_EQ_PAST];
	float row[C_EQ_N];
	float err = 0.0f;

	memcpy(past, b->past, sizeof(past));
	for (int i = 0; i < YSF_FRAME_SYMS; i++) {
		float y = 0.0f;
		float s;

		row_of(x, i, past, row);
		for (int k = 0; k < C_EQ_N; k++)
			y += w[k] * row[k];
		s = i < YSF_SYNC_SYMS ? (float)ysf_sync[i] : slice(y);
		if (i >= b->from)
			err += (y - s) * (y - s);
		past_add(past, s);
		sym[i] = y;
	}
	return sqrtf(err / (float)(YSF_FRAME_SYMS - b->from));
}

// Nothing known of what came before the next frame
static void before_none(struct ysf_demod *d)
{
	memset(d->before.past, 0, sizeof(d->before.past));
	d->before.from = C_EQ_FROM;
}

// The next frame comes after this one
static void before_is(struct ysf_demod *d, const float *sym)
{
	for (int i = 0; i < YSF_FRAME_SYMS; i++)
		past_add(d->before.past, i < YSF_SYNC_SYMS ? (float)ysf_sync[i] : slice(sym[i]));
	d->before.from = 0;
}

// Least squares: the sums (the upper half filled in) solved, held to w0 where they do not tell
static void eq_solve(double a[C_EQ_N][C_EQ_N + 1], const float *w0, float keep, float *w)
{
	double power = 0.0;

	for (int k = 0; k < C_EQ_TAPS; k++)
		power += a[k][k] / C_EQ_TAPS;
	for (int k = 0; k < C_EQ_N; k++) {
		const double hold = (double)keep * (k < C_EQ_TAPS ? power : a[k][k]) + 1e-12;

		for (int j = 0; j < k; j++)
			a[k][j] = a[j][k];
		a[k][k] += hold;
		a[k][C_EQ_N] += hold * (double)w0[k];
	}

	// Gauss-Jordan; symmetric and positive: no pivoting
	for (int k = 0; k < C_EQ_N; k++) {
		const double p = 1.0 / a[k][k];

		for (int j = k; j <= C_EQ_N; j++)
			a[k][j] *= p;
		for (int r = 0; r < C_EQ_N; r++) {
			const double f = a[r][k];

			if (r == k || f == 0.0)
				continue;
			for (int j = k; j <= C_EQ_N; j++)
				a[r][j] -= f * a[k][j];
		}
	}
	for (int k = 0; k < C_EQ_N; k++)
		w[k] = (float)a[k][C_EQ_N];
}

// The sums of the taps among each other at one place, symbols from..to: the same whatever the symbols are
static void taps_sums(const float *x, int from, int to, double a[C_EQ_N][C_EQ_N + 1])
{
	memset(a, 0, sizeof(double[C_EQ_N][C_EQ_N + 1]));
	for (int k = 0; k < C_EQ_TAPS; k++)
		for (int i = from; i < to; i++) {
			const float *at = &x[i * YSF_SPS + (k - C_EQ_HALF) * C_EQ_STEP];

			for (int j = k; j < C_EQ_TAPS; j++)
				a[k][j] += (double)(at[0] * at[(j - k) * C_EQ_STEP]);
		}
}

// The equalizer that fits the frame's symbols best (least squares), held to w0 where the
// frame does not tell; taps: its sums
static void eq_fit(const float *x, const struct before *b, double taps[C_EQ_N][C_EQ_N + 1], const float *sym,
	const float *w0, float keep, float *w)
{
	double a[C_EQ_N][C_EQ_N + 1];
	float past[C_EQ_PAST];
	float row[C_EQ_N];

	memcpy(a, taps, sizeof(a));
	memcpy(past, b->past, sizeof(past));
	for (int i = 0; i < YSF_FRAME_SYMS; i++) {
		const float s = i < YSF_SYNC_SYMS ? (float)ysf_sync[i] : slice(sym[i]);

		row_of(x, i, past, row);
		for (int k = 0; k < C_EQ_N && i >= b->from; k++) {
			for (int j = k > C_EQ_TAPS ? k : C_EQ_TAPS; j < C_EQ_N; j++)
				a[k][j] += (double)(row[k] * row[j]);
			a[k][C_EQ_N] += (double)(row[k] * s);
		}
		past_add(past, s);
	}
	eq_solve(a, w0, keep, w);
}

// From w on, the frame's own fit in a few rounds
static float eq_rounds(const float *x, const struct before *b, float *w, float *sym)
{
	double taps[C_EQ_N][C_EQ_N + 1];
	float err = eq_run(x, b, w, sym);

	taps_sums(x, b->from, YSF_FRAME_SYMS, taps);
	for (int r = 0; r < C_EQ_ROUNDS; r++) {
		float w2[C_EQ_N];
		float s2[YSF_FRAME_SYMS];
		float e2;

		eq_fit(x, b, taps, sym, w, r == 0 ? 0.01f : 0.001f, w2);
		e2 = eq_run(x, b, w2, s2);
		if (e2 >= err)
			break;
		err = e2;
		memcpy(w, w2, sizeof(w2));
		memcpy(sym, s2, sizeof(s2));
	}
	return err;
}

// One start for the equalizer tried: better than what the frame has so far, it is taken
static void eq_try(struct ysf_demod *d, int way, int shift, const float *w0, struct ysf_demod_frame *f, float *best)
{
	float w[C_EQ_N];
	float s[YSF_FRAME_SYMS];
	float e;

	memcpy(w, w0, sizeof(w));
	e = eq_rounds(&d->buf[way][d->start + shift], &d->before, w, s);
	if (e >= f->err)
		return;
	f->err = e;
	d->w_way = way;
	d->w_shift = shift;
	memcpy(best, w, sizeof(w));
	memcpy(f->sym, s, sizeof(s));
}
//
// The known start of a frame (addition 100, 2027-01-03). The sync's 20 symbols are too few to fit an
// equalizer to, least of all through two rigs in a row, the transmitter's speech filters and the
// receiver's: a clean signal was left unread for a long time. After the sync comes the FICH, 100
// symbols that say little: which frame of how many, and of what kind. So there are a few dozen
// possible ones, and with the right one 120 symbols are known. The equalizer is fitted to these;
// how well it then does on the rest of the frame, which it has not seen, tells the right one
//

static void fichs_design(struct ysf_demod *d)
{
	// DN and VW, direct and from a room; of 7 and of 8 frames, their headers and ends
	for (int k = 0; k < 4; k++)
		for (int ft = 7; ft >= 6; ft--)
			for (int fn = -2; fn <= ft && d->fichs < C_FICHS; fn++) {
				struct ysf_fich f = { .ft = (uint8_t)ft };
				int8_t sym[YSF_FRAME_SYMS];

				f.fi = fn == -2 ? YSF_FI_TERM : fn == -1 ? YSF_FI_HEADER : YSF_FI_COMM;
				f.fn = fn < 0 ? 0 : (uint8_t)fn;
				f.dt = k < 2 ? YSF_DT_VD2 : YSF_DT_VW;
				f.voip = k % 2 != 0;
				ysf_tx_fich(sym, &f);
				memcpy(d->fich[d->fichs++], sym, C_KNOWN);
			}
}

// The RMS error on what follows the known start; given up as soon as it cannot stay below most
static float eq_rest(const float *x, const struct before *b, const float *w, const float *known, float most)
{
	const float stop = most * most * (YSF_FRAME_SYMS - C_KNOWN);
	float past[C_EQ_PAST];
	float row[C_EQ_N];
	float err = 0.0f;

	memcpy(past, b->past, sizeof(past));
	for (int i = 0; i < C_KNOWN; i++)
		past_add(past, known[i]);
	for (int i = C_KNOWN; i < YSF_FRAME_SYMS && err < stop; i++) {
		float y = 0.0f;
		float s;

		row_of(x, i, past, row);
		for (int k = 0; k < C_EQ_N; k++)
			y += w[k] * row[k];
		s = slice(y);
		err += (y - s) * (y - s);
		past_add(past, s);
	}
	return sqrtf(err / (YSF_FRAME_SYMS - C_KNOWN));
}

static void known_try(struct ysf_demod *d, struct ysf_demod_frame *f, float *best)
{
	enum { OWN = C_EQ_N + 1 - C_EQ_TAPS, SHIFTS = 2 * C_KNOWN_SHIFT / C_EQ_STEP + 1 };
	static const float C_KEEP[2] = { 1e-3f, 1e-5f };	/* the careful fit, and the sharp one where that finds none */
	const float none[C_EQ_N] = { 0 };
	double taps[SHIFTS][C_EQ_N][C_EQ_N + 1];
	double a[C_EQ_N][C_EQ_N + 1];
	float fit[2][C_EQ_N];
	float s[YSF_FRAME_SYMS];
	float least[2] = { C_KNOWN_MAX, C_KNOWN_MAX };
	int at[2] = { 0, 0 };
	int use;
	float e;

	if (d->fails >= C_KNOWN_FAILS && d->fails % C_KNOWN_FAILS != 0) {
		d->fails++;
		return;
	}
	for (int i = 0; i < SHIFTS; i++)
		taps_sums(&d->buf[0][d->start - C_KNOWN_SHIFT + i * C_EQ_STEP], d->before.from, C_KNOWN, taps[i]);
	for (int k = 0; k < d->fichs; k++) {
		float known[C_KNOWN];
		float own[C_KNOWN][OWN];	/* this header's: the past, the offset and the symbol itself */
		double oo[OWN][OWN] = { { 0.0 } };
		float past[C_EQ_PAST];

		memcpy(past, d->before.past, sizeof(past));
		for (int i = 0; i < C_KNOWN; i++) {
			known[i] = (float)d->fich[k][i];
			memcpy(own[i], past, sizeof(past));
			own[i][C_EQ_PAST] = 1.0f;
			own[i][C_EQ_PAST + 1] = known[i];
			past_add(past, known[i]);
			for (int r = 0; r < OWN && i >= d->before.from; r++)
				for (int c = r; c < OWN; c++)
					oo[r][c] += (double)(own[i][r] * own[i][c]);
		}
		for (int n = 0; n < SHIFTS; n++) {
			const int shift = n * C_EQ_STEP - C_KNOWN_SHIFT;
			const float *x = &d->buf[0][d->start + shift];
			float w[C_EQ_N];

			memcpy(a, taps[n], sizeof(a));
			for (int r = 0; r < C_EQ_TAPS; r++) {
				float sum[OWN] = { 0.0f };

				for (int i = d->before.from; i < C_KNOWN; i++) {
					const float v = x[i * YSF_SPS + (r - C_EQ_HALF) * C_EQ_STEP];

					for (int c = 0; c < OWN; c++)
						sum[c] += v * own[i][c];
				}
				for (int c = 0; c < OWN; c++)
					a[r][C_EQ_TAPS + c] = (double)sum[c];
			}
			for (int r = 0; r < OWN - 1; r++)
				for (int c = r; c < OWN; c++)
					a[C_EQ_TAPS + r][C_EQ_TAPS + c] = oo[r][c];
			for (int t = 0; t < 2 && (t == 0 || least[0] >= C_KNOWN_MAX); t++) {
				double b[C_EQ_N][C_EQ_N + 1];

				memcpy(b, a, sizeof(b));
				eq_solve(b, none, C_KEEP[t], w);
				e = eq_rest(x, &d->before, w, known, least[t]);
				if (e < least[t]) {
					least[t] = e;
					at[t] = shift;
					memcpy(fit[t], w, sizeof(w));
				}
			}
		}
	}
	use = least[0] < C_KNOWN_MAX ? 0 : 1;
	e = 1e9f;
	if (least[use] < C_KNOWN_MAX)
		e = eq_rounds(&d->buf[0][d->start + at[use]], &d->before, fit[use], s);
	if (e >= C_GOOD || ysf_fich_errs(s) < 0) {
		d->fails++;
		return;
	}
	d->fails = 0;
	if (e >= f->err && ysf_fich_errs(f->sym) >= 0)
		return;
	f->err = e;
	d->w_way = 0;
	d->w_shift = at[use];
	memcpy(best, fit[use], sizeof(fit[use]));
	memcpy(f->sym, s, sizeof(s));
}

static void frame_symbols(struct ysf_demod *d, struct ysf_demod_frame *f)
{
	float best[C_EQ_N] = { 0 };
	const int way = d->w_way;
	const int shift = d->w_shift;
	bool reads = false;
	int errs;

	f->err = 1e9f;
	if (d->w_any)
		eq_try(d, way, shift, d->w, f, best);
	if (d->w_any && !d->w_good && !d->is_if) {
		errs = ysf_fich_errs(f->sym);
		reads = errs >= 0 && errs <= C_READS;		/* of the last frame, and it does for this one */
	}
	if (!d->w_good && !reads && d->learned)
		eq_try(d, d->learned_way, d->learned_shift, d->learned_w, f, best);	/* the rig's filters stay the same */
	// Level and offset by the sync alone, each way; all of them until one is good
	for (int k = 0; k < C_WAYS && !reads; k++) {
		float w[C_EQ_N] = { 0 };
		float gain;
		float mid;

		if (d->is_if ? k != d->way : d->w_good && k != way)
			continue;
		sync_at(&d->buf[k][d->start], &gain, &mid);
		if (fabsf(gain) < 1e-9f)
			gain = 1e-9f;
		w[C_EQ_HALF] = 1.0f / gain;
		w[C_EQ_N - 1] = -mid / gain;
		eq_try(d, k, 0, w, f, best);
	}
	errs = ysf_fich_errs(f->sym);
	// A wrong equalizer may talk itself into a small error: whether the FICH can be read tells
	if (!d->is_if && !reads && (errs < 0 || (f->err >= C_GOOD && errs > C_READS)))
		known_try(d, f, best);
	d->w_good = f->err < C_GOOD && (d->is_if || ysf_fich_errs(f->sym) >= 0);
	if (!d->w_any || d->w_way != way || d->w_shift != shift)
		d->w_home = d->w_shift;
	d->w_any = true;
	memcpy(d->w, best, sizeof(best));
	if (d->w_good)
		before_is(d, f->sym);
	else
		before_none(d);
	if (d->w_good && f->sure) {
		d->learned = true;
		d->learned_way = d->w_way;
		d->learned_shift = d->w_shift;
		memcpy(d->learned_w, best, sizeof(best));
	}
}

// The sync was found a few samples from where it was expected: most of that is its own uncertainty, so
// the equalizer stays where it was (a sharp one does not stand a sample). Where the clocks differ it
// does get away from it in the end: a whole tap at a time it comes back, the taps moved along
static void keep_place(struct ysf_demod *d, int moved)
{
	if (!d->w_any)
		return;
	d->w_shift -= moved;
	while (d->w_shift - d->w_home >= C_EQ_STEP) {
		memmove(&d->w[1], &d->w[0], (C_EQ_TAPS - 1) * sizeof(d->w[0]));
		d->w[0] = 0.0f;
		d->w_shift -= C_EQ_STEP;
	}
	while (d->w_shift - d->w_home <= -C_EQ_STEP) {
		memmove(&d->w[0], &d->w[1], (C_EQ_TAPS - 1) * sizeof(d->w[0]));
		d->w[C_EQ_TAPS - 1] = 0.0f;
		d->w_shift += C_EQ_STEP;
	}
}

// The symbols decided, against what came in at their places: a straight line through them
// gives the deviation and the offset, the rest is the error
static void measure(const struct ysf_demod *d, struct ysf_demod_frame *f)
{
	const float *x = &d->buf[0][d->start];
	double ss = 0.0;
	double xx = 0.0;
	double sx = 0.0;
	double ms = 0.0;
	double mx = 0.0;
	double slope;
	double rest;

	for (int i = 0; i < YSF_FRAME_SYMS; i++) {
		ms += (double)(i < YSF_SYNC_SYMS ? (float)ysf_sync[i] : slice(f->sym[i])) / YSF_FRAME_SYMS;
		mx += (double)x[i * YSF_SPS] / YSF_FRAME_SYMS;
	}
	for (int i = 0; i < YSF_FRAME_SYMS; i++) {
		const double s = (double)(i < YSF_SYNC_SYMS ? (float)ysf_sync[i] : slice(f->sym[i])) - ms;
		const double v = (double)x[i * YSF_SPS] - mx;

		ss += s * s;
		xx += v * v;
		sx += s * v;
	}
	slope = sx / ss;
	rest = xx - slope * sx;
	f->raw_err = fabs(slope) > 1e-9 ? (float)(sqrt((rest > 0.0 ? rest : 0.0) / YSF_FRAME_SYMS) / fabs(slope)) : 9.9f;
	f->dev_hz = d->is_if ? (float)(fabs(slope) * 3.0 * (double)C_IF_FULL_HZ) : 0.0f;
	f->inverted = slope < 0.0;
}

//
// Samples in
//

// Not following: every place not looked at yet
static void look(struct ysf_demod *d)
{
	for (; !d->locked && d->scan + (YSF_SYNC_SYMS - 1) * YSF_SPS < d->n; d->scan++) {
		if (d->scan < C_MARGIN)
			continue;
		for (int k = 0; k < (d->is_if ? 1 : C_WAYS); k++) {
			const float c = fabsf(sync_at(&d->buf[k][d->scan], NULL, NULL));	/* upside down is fine */

			if (c > C_FOUND && c > d->best) {
				d->best = c;
				d->best_way = k;
				d->best_at = d->scan;
			}
		}
		if (d->best > 0.0f && d->scan - d->best_at >= C_PEAK_WAIT) {
			d->locked = true;
			d->fresh = true;
			d->lost = 0;
			d->way = d->best_way;
			d->start = d->best_at;
			d->best = 0.0f;
		}
	}
}

static void follow(struct ysf_demod *d, ysf_demod_cb frame, void *ud)
{
	struct ysf_demod_frame f;
	const float *b = d->buf[d->way];
	float best = -1.0f;
	int at = d->start;

	if (d->n < d->start + C_FRAME + C_MARGIN + C_SLIP)
		return;
	for (int s = -C_SLIP; s <= C_SLIP; s++) {
		const float c = fabsf(sync_at(&b[d->start + s], NULL, NULL));

		if (c > best) {
			best = c;
			at = d->start + s;
		}
	}
	f.sure = best >= C_KEPT;
	if (f.sure) {
		keep_place(d, at - d->start);
		d->start = at;
		d->lost = 0;
	} else {
		d->lost++;
	}
	d->scan = d->start + (d->fresh ? C_PEAK_WAIT : C_FRAME / 2);	/* where to look on from, should this be the last */
	f.first = d->fresh;
	d->fresh = false;
	frame_symbols(d, &f);
	measure(d, &f);
	d->start += C_FRAME;
	if (!frame(&f, ud) || d->lost >= C_LOST)
		unlock(d);
}

static void room(struct ysf_demod *d)
{
	const int from = (d->locked ? d->start : d->best > 0.0f ? d->best_at : d->scan) - 2 * C_MARGIN;
	const int drop = from > 0 ? from : C_FRAME;	/* always above 0: a frame is taken as soon as it is there */

	if (d->n < C_BUF)
		return;
	for (int k = 0; k < C_WAYS; k++)
		memmove(d->buf[k], d->buf[k] + drop, (size_t)(d->n - drop) * sizeof(float));
	d->n -= drop;
	d->start -= drop;
	d->best_at -= drop;
	d->scan = d->scan > drop ? d->scan - drop : 0;
}

void ysf_demod_push(struct ysf_demod *d, const float *in, size_t n, ysf_demod_cb frame, void *ud)
{
	const float a = expf(-1.0f / (C_DEEMPH_S * YSF_RATE));

	for (size_t i = 0; i < n; i++) {
		float x = in[i];
		float y = 0.0f;
		float v;

		judge_input(d, x);
		if (d->is_if)
			x = if_demod(d, x);
		room(d);
		d->hist[d->hpos] = x;
		d->hpos = (d->hpos + 1) % C_TAPS;
		for (int k = 0; k < C_TAPS; k++)
			y += d->rrc[k] * d->hist[(d->hpos + k) % C_TAPS];
		v = (y - a * d->prev) / (1.0f - a);	/* the de-emphasis undone */
		d->prev = y;
		d->buf[0][d->n] = y;
		d->buf[1][d->n] = v;
		d->buf[2][d->n] = lows_back(d, 0, y);
		d->buf[3][d->n] = lows_back(d, 1, v);
		d->buf[4][d->n] = lows_back(d, 2, d->buf[2][d->n]);
		d->buf[5][d->n] = lows_back(d, 3, d->buf[3][d->n]);
		d->n++;
		if (d->locked)
			follow(d, frame, ud);
		else
			look(d);
	}
}
