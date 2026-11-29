// SPDX-License-Identifier: GPL-3.0-or-later
//
// Host test (addition 36): the CW decoder on keyed tones made here: text, speed, the
// rates of the streams, a tone off the pitch, silence, clear
//

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/cw_decode.h"

static int G_FAILS;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
		G_FAILS++; \
	} \
} while (0)

#define C_MAX_SAMPLES	(48000u * 30u)

static float G_PCM[C_MAX_SAMPLES];

// A small deterministic noise source
static uint32_t G_SEED = 12345u;

static float noise(void)
{
	G_SEED = G_SEED * 1664525u + 1013904223u;
	return ((float)(G_SEED >> 8) / 16777216.0f - 0.5f) * 2.0f;
}

// Morse for the letters used here
static const char *morse(char c)
{
	switch (c) {
	case 'C': return "-.-.";
	case 'Q': return "--.-";
	case 'T': return "-";
	case 'E': return ".";
	case 'S': return "...";
	case 'P': return ".--.";
	case 'A': return ".-";
	case 'R': return ".-.";
	case 'I': return "..";
	default: return "";
	}
}

// Text keyed at wpm on a tone of hz, with noise; samples written into G_PCM
static size_t key_text(const char *text, int wpm, float hz, uint32_t rate, float tone, float hiss)
{
	const size_t dit = (size_t)(1.2 / wpm * rate);
	size_t n = 0;
	double ph = 0.0;

	// Silence first: the floor settles
	for (size_t i = 0; i < rate / 2; i++)
		G_PCM[n++] = hiss * noise();
	for (const char *p = text; *p != '\0'; p++) {
		if (*p == ' ') {
			for (size_t i = 0; i < 4 * dit; i++)	/* 3 after the letter + 4: 7 */
				G_PCM[n++] = hiss * noise();
			continue;
		}
		for (const char *s = morse(*p); *s != '\0'; s++) {
			const size_t len = *s == '.' ? dit : 3 * dit;

			for (size_t i = 0; i < len; i++) {
				ph += 2.0 * 3.14159265358979 * hz / rate;
				G_PCM[n++] = tone * (float)sin(ph) + hiss * noise();
			}
			for (size_t i = 0; i < dit; i++)
				G_PCM[n++] = hiss * noise();
		}
		for (size_t i = 0; i < 2 * dit; i++)	/* letter space: 3 dits with the one above */
			G_PCM[n++] = hiss * noise();
	}
	for (size_t i = 0; i < rate; i++)
		G_PCM[n++] = hiss * noise();
	return n;
}

// Fed in uneven chunks, as audio comes
static void feed_all(struct cw_decode *d, size_t n, int pitch)
{
	for (size_t i = 0; i < n; i += 997)
		cw_decode_feed(d, G_PCM + i, n - i < 997 ? n - i : 997, pitch);
}

int main(void)
{
	static struct cw_decode d;
	size_t n;

	// 48 kHz, 20 WPM, 600 Hz
	cw_decode_init(&d, 48000);
	n = key_text("CQ TEST", 20, 600.0f, 48000, 0.3f, 0.01f);
	feed_all(&d, n, 600);
	// The first letter may have a stray noise dit in front (the silence before it, as
	// x6100_trx): the words after it
	CHECK(strstr(cw_decode_text(&d), "Q TEST") != NULL);
	CHECK(abs(cw_decode_wpm(&d) - 20) <= 2);
	CHECK(d.count >= 7);

	// 16 kHz (the usual LAN rate), 30 WPM, the rig's pitch at 700 Hz
	cw_decode_init(&d, 16000);
	n = key_text("PARIS PARIS", 30, 700.0f, 16000, 0.3f, 0.02f);
	feed_all(&d, n, 700);
	CHECK(strstr(cw_decode_text(&d), "PARIS") != NULL);
	CHECK(abs(cw_decode_wpm(&d) - 30) <= 3);

	// Clear: the text goes, decoding goes on
	cw_decode_clear_text(&d);
	CHECK(cw_decode_text(&d)[0] == '\0');
	n = key_text("TEST", 30, 700.0f, 16000, 0.3f, 0.02f);
	feed_all(&d, n, 700);
	CHECK(strstr(cw_decode_text(&d), "TEST") != NULL);

	// A tone far off the pitch: nothing; noise only: a stray character at most now and then
	// (as x6100_trx: noise peaks well over the floor count as a tone)
	cw_decode_init(&d, 16000);
	n = key_text("CQ TEST", 20, 1500.0f, 16000, 0.3f, 0.02f);
	feed_all(&d, n, 600);
	CHECK(strstr(cw_decode_text(&d), "CQ") == NULL);
	cw_decode_init(&d, 48000);
	n = key_text("", 20, 600.0f, 48000, 0.0f, 0.05f);
	feed_all(&d, n, 600);
	CHECK(strlen(cw_decode_text(&d)) <= 4);

	// No rate or pitch: nothing happens
	cw_decode_init(&d, 0);
	cw_decode_feed(&d, G_PCM, 1000, 600);
	CHECK(d.len == 0);

	if (G_FAILS != 0) {
		fprintf(stderr, "test_cw_decode: %d failure(s)\n", G_FAILS);
		return EXIT_FAILURE;
	}
	return EXIT_SUCCESS;
}
