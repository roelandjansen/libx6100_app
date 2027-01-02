// SPDX-License-Identifier: GPL-3.0-or-later
//
// A WAV file written as the audio comes. See wav_out.h.
//

#include "core/wav_out.h"

#include <math.h>
#include <string.h>

#define C_HEADER	44
#define C_TEXT		240		/* of the comment, at most */

static void le16(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void le32(uint8_t *p, uint32_t v)
{
	le16(p, v);
	le16(p + 2, v >> 16);
}

static void put(struct wav_out *w, const void *p, size_t n)
{
	if (fwrite(p, 1, n, w->f) != n)
		w->failed = true;
}

static void put_at(struct wav_out *w, long at, uint32_t v)
{
	uint8_t b[4];

	le32(b, v);
	if (fseek(w->f, at, SEEK_SET) != 0)
		w->failed = true;
	put(w, b, sizeof(b));
}

bool wav_out_open(struct wav_out *w, const char *path, uint32_t rate)
{
	uint8_t h[C_HEADER] = { 0 };

	memset(w, 0, sizeof(*w));
	if (strlen(path) >= sizeof(w->path))
		return false;
	snprintf(w->path, sizeof(w->path), "%s", path);
	snprintf(w->part, sizeof(w->part), "%s.part", path);
	w->f = fopen(w->part, "wb");
	if (w->f == NULL)
		return false;
	memcpy(h, "RIFF", 4);
	memcpy(h + 8, "WAVEfmt ", 8);
	le32(h + 16, 16);
	le16(h + 20, 1);		/* PCM */
	le16(h + 22, 1);		/* mono */
	le32(h + 24, rate);
	le32(h + 28, rate * 2);
	le16(h + 32, 2);
	le16(h + 34, 16);
	memcpy(h + 36, "data", 4);
	put(w, h, sizeof(h));
	return true;
}

void wav_out_write(struct wav_out *w, const float *in, size_t n)
{
	uint8_t b[512];

	while (w->f != NULL && n > 0) {
		const size_t m = n < sizeof(b) / 2 ? n : sizeof(b) / 2;

		for (size_t i = 0; i < m; i++) {
			const float v = fmaxf(-32768.0f, fminf(32767.0f, in[i] * 32768.0f));

			le16(b + 2 * i, (uint32_t)lrintf(v) & 0xffffu);
		}
		put(w, b, 2 * m);
		w->frames += (uint32_t)m;
		in += m;
		n -= m;
	}
}

bool wav_out_close(struct wav_out *w, const char *comment)
{
	const uint32_t data = w->frames * 2;
	const uint32_t text = (uint32_t)strnlen(comment, C_TEXT - 1) + 1;
	const uint32_t even = (text + 1) & ~1u;
	uint8_t h[20] = { 0 };
	uint8_t t[C_TEXT + 1] = { 0 };

	if (w->f == NULL)
		return false;
	memcpy(h, "LIST", 4);
	le32(h + 4, 12 + even);
	memcpy(h + 8, "INFOICMT", 8);
	le32(h + 16, text);
	memcpy(t, comment, text - 1);
	put(w, h, sizeof(h));
	put(w, t, even);
	put_at(w, 4, C_HEADER - 8 + data + 20 + even);
	put_at(w, 40, data);
	if (fclose(w->f) != 0)
		w->failed = true;
	w->f = NULL;
	if (!w->failed && rename(w->part, w->path) == 0)
		return true;
	(void)remove(w->part);
	return false;
}
