// SPDX-License-Identifier: GPL-3.0-or-later
//
// Addition 36: the CW decoder of x6100_trx (libx6100 tools/x6100_trx.c), per instance
// and at any audio rate. See cw_decode.h.
//

#include "core/cw_decode.h"

#include <math.h>
#include <string.h>

#define C_BLOCK_N	64		/* Goertzel block: 8 ms at 8 kHz */
#define C_DIT_MIN	24.0f		/* 50 WPM */
#define C_DIT_MAX	240.0f		/* 5 WPM */
#define C_DIT_START	80.0f		/* 15 WPM to start with */
#define C_PI		3.14159265f

static const char *const C_MORSE[][2] = {
	{ ".-", "A" }, { "-...", "B" }, { "-.-.", "C" }, { "-..", "D" }, { ".", "E" }, { "..-.", "F" },
	{ "--.", "G" }, { "....", "H" }, { "..", "I" }, { ".---", "J" }, { "-.-", "K" }, { ".-..", "L" },
	{ "--", "M" }, { "-.", "N" }, { "---", "O" }, { ".--.", "P" }, { "--.-", "Q" }, { ".-.", "R" },
	{ "...", "S" }, { "-", "T" }, { "..-", "U" }, { "...-", "V" }, { ".--", "W" }, { "-..-", "X" },
	{ "-.--", "Y" }, { "--..", "Z" }, { "-----", "0" }, { ".----", "1" }, { "..---", "2" },
	{ "...--", "3" }, { "....-", "4" }, { ".....", "5" }, { "-....", "6" }, { "--...", "7" },
	{ "---..", "8" }, { "----.", "9" }, { ".-.-.-", "." }, { "--..--", "," }, { "..--..", "?" },
	{ "-..-.", "/" }, { "-...-", "=" }, { ".-.-.", "+" }, { "-....-", "-" }, { ".--.-.", "@" },
	{ "---...", ":" }, { ".----.", "'" }, { "-.--.", "(" }, { "-.--.-", ")" }, { "...-.-", "<SK>" },
	{ ".-...", "<AS>" }, { "-.-.-", "<KA>" }, { "........", "<HH>" },
};

void cw_decode_init(struct cw_decode *d, uint32_t rate)
{
	memset(d, 0, sizeof(*d));
	d->rate = rate;
	d->decim = rate >= 12000u ? (int)((rate + 4000u) / 8000u) : 1;
	d->block_rate = (float)rate / (float)d->decim;
	d->dit_ms = C_DIT_START;
}

void cw_decode_reset(struct cw_decode *d)
{
	cw_decode_init(d, d->rate);
}

//
// Output
//

static void put(struct cw_decode *d, const char *s)
{
	for (; *s != '\0'; s++) {
		if (d->len == CW_DECODE_TEXT) {	/* full: the oldest goes */
			memmove(d->text, d->text + 1, CW_DECODE_TEXT - 1);
			d->len--;
		}
		d->text[d->len++] = *s;
		d->text[d->len] = '\0';
		d->count++;
	}
}

// The letter received; unknown: *
static void letter(struct cw_decode *d)
{
	const char *c = "*";

	if (d->nsym == 0)
		return;
	d->sym[d->nsym] = '\0';
	for (size_t i = 0; i < sizeof(C_MORSE) / sizeof(C_MORSE[0]); i++) {
		if (strcmp(C_MORSE[i][0], d->sym) == 0)
			c = C_MORSE[i][1];
	}
	put(d, c);
	d->nsym = 0;
	d->word_done = false;
}

static void space(struct cw_decode *d)
{
	if (d->word_done || d->len == 0)
		return;
	put(d, " ");
	d->word_done = true;
}

//
// One block (8 ms at 8 kHz): the tone level, the key, the timing
//

static void block(struct cw_decode *d, int pitch)
{
	const float block_ms = 1000.0f * C_BLOCK_N / d->block_rate;
	const float w = 2.0f * C_PI * (float)pitch / d->block_rate;
	const float coeff = 2.0f * cosf(w);
	float s1 = 0.0f;
	float s2 = 0.0f;
	float m;
	float span;
	bool on;

	for (int i = 0; i < C_BLOCK_N; i++) {
		const float s0 = d->blk[i] + coeff * s1 - s2;

		s2 = s1;
		s1 = s0;
	}
	m = sqrtf(fmaxf(s1 * s1 + s2 * s2 - coeff * s1 * s2, 0.0f));

	// Floor: the average noise level, followed only while no tone is keyed and only on
	// blocks that are clearly noise; peak: up at once, down slowly
	if (!d->key && (m < d->floor + 0.3f * (d->peak - d->floor) || d->peak < 5.0f * d->floor))
		d->floor = fmaxf(d->floor + (m - d->floor) * 0.02f, 1e-4f);	/* never 0 */
	d->peak = m > d->peak ? m : d->peak - (d->peak - d->floor) * 0.003f;

	span = d->peak - d->floor;
	d->level = span > 0.0f ? fminf(fmaxf((m - d->floor) / span, 0.0f), 1.0f) : 0.0f;
	if (d->peak < d->floor * 5.0f || d->settle < 40)	/* < 14 dB, or settling (0.3 s) */
		on = false;
	else
		on = d->key ? m > d->floor + 0.4f * span : m > d->floor + 0.6f * span;

	d->run++;
	d->settle += d->settle < 40;

	if (on == d->key) {
		d->pend = 0;
	} else if (++d->pend >= 2) {
		const float ms = (float)(d->run - d->pend) * block_ms;	/* the state that ends */

		if (d->key && ms < 0.3f * d->dit_ms) {
			// Far shorter than a dit: a noise blip, not a symbol
		} else if (d->key) {
			// A mark ended: under 2 dits a dit, else a dah; the dit length follows
			if (ms < 2.0f * d->dit_ms) {
				if (d->nsym < (int)sizeof(d->sym) - 1)
					d->sym[d->nsym++] = '.';
				d->dit_ms = ms < d->dit_ms ? 0.5f * (d->dit_ms + ms) : 0.8f * d->dit_ms + 0.2f * ms;
			} else {
				if (d->nsym < (int)sizeof(d->sym) - 1)
					d->sym[d->nsym++] = '-';
				d->dit_ms = ms > 4.5f * d->dit_ms ? ms / 3.0f : 0.8f * d->dit_ms + 0.2f * ms / 3.0f;
			}
			d->dit_ms = fminf(fmaxf(d->dit_ms, C_DIT_MIN), C_DIT_MAX);
		}
		d->key = on;
		d->run = d->pend;
		d->pend = 0;
	}

	// Silence: a letter after 2 dits, a word after 5
	if (!d->key) {
		const float gap = (float)d->run * block_ms;

		if (gap > 2.0f * d->dit_ms)
			letter(d);
		if (gap > 5.0f * d->dit_ms)
			space(d);
	}
}

void cw_decode_feed(struct cw_decode *d, const float *pcm, size_t n, int pitch_hz)
{
	if (d->rate == 0 || pitch_hz <= 0)
		return;
	for (size_t i = 0; i < n; i++) {
		d->dec_acc += pcm[i];
		if (++d->dec_n < d->decim)
			continue;
		d->blk[d->nblk++] = d->dec_acc / (float)d->decim;
		d->dec_acc = 0.0f;
		d->dec_n = 0;
		if (d->nblk == C_BLOCK_N) {
			block(d, pitch_hz);
			d->nblk = 0;
		}
	}
}

int cw_decode_wpm(const struct cw_decode *d)
{
	return (int)lroundf(1200.0f / d->dit_ms);
}

const char *cw_decode_text(const struct cw_decode *d)
{
	return d->text;
}

void cw_decode_clear_text(struct cw_decode *d)
{
	d->text[0] = '\0';
	d->len = 0;
	d->word_done = true;
}
