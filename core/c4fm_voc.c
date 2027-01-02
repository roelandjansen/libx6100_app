// SPDX-License-Identifier: GPL-3.0-or-later
//
// C4FM's vocoder: mbelib-neo. See c4fm_voc.h.
//

#include "core/c4fm_voc.h"

#ifdef C4FM_MBE
#include <mbelib-neo/mbelib.h>
#endif

// The silence AMBE+2's chips know (pitch 124), first bit first
void c4fm_voc_silence(uint8_t bit[49])
{
	static const uint8_t C_BYTES[7] = { 0xf8, 0x01, 0xa9, 0x9f, 0x8c, 0xe0, 0x80 };

	for (int i = 0; i < 49; i++)
		bit[i] = (C_BYTES[i / 8] >> (7 - i % 8)) & 1;
}

//
// Decoder
//

#ifdef C4FM_MBE

// Where the 72 bits of a V/D mode 1 voice frame go in mbelib's ambe_fr (DSD's table, Copyright
// (C) 2010 DSD Author, ISC licence): word and bit of the first and the second bit of a symbol
static const uint8_t C_W1[36] = { 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 2, 0, 2, 0, 2, 0, 2, 0, 2, 0, 2, 0, 2 };
static const uint8_t C_B1[36] = { 23, 10, 22, 9, 21, 8, 20, 7, 19, 6, 18, 5, 17, 4, 16, 3, 15, 2, 14, 1, 13, 0, 12, 10, 11, 9, 10, 8, 9, 7, 8, 6, 7, 5, 6, 4 };
static const uint8_t C_W2[36] = { 0, 2, 0, 2, 0, 2, 0, 2, 0, 3, 0, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3 };
static const uint8_t C_B2[36] = { 5, 3, 4, 2, 3, 1, 2, 0, 1, 13, 0, 12, 22, 11, 21, 10, 20, 9, 19, 8, 18, 7, 17, 6, 16, 5, 15, 4, 14, 3, 13, 2, 12, 1, 11, 0 };

static struct {
	mbe_parms cur;
	mbe_parms prev;
	mbe_parms prev_enh;
} G_DEC;

bool c4fm_voc_can_decode(void)
{
	return true;
}

void c4fm_voc_decode_reset(void)
{
	mbe_initMbeParms(&G_DEC.cur, &G_DEC.prev, &G_DEC.prev_enh);
}

bool c4fm_voc_decode(const struct ysf_voice *v, float pcm[C4FM_VOC_N])
{
	mbe_process_result res;
	short s[C4FM_VOC_N];
	char d[88];
	int rc;

	mbe_initProcessResult(&res);
	if (v->kind == YSF_VOICE_AMBE72) {
		char fr[4][24] = { { 0 } };

		for (int i = 0; i < 36; i++) {
			fr[C_W1[i]][C_B1[i]] = (char)v->bit[2 * i];
			fr[C_W2[i]][C_B2[i]] = (char)v->bit[2 * i + 1];
		}
		rc = mbe_processAmbe3600x2450Frame(s, &res, fr, d, &G_DEC.cur, &G_DEC.prev, &G_DEC.prev_enh);
	} else if (v->kind == YSF_VOICE_AMBE49) {
		for (int i = 0; i < 49; i++)
			d[i] = (char)v->bit[i];
		// Two of three right is corrected; mbelib repeats the last frame over three wrong (a
		// tone over five): a third of the bits it was made for are seen here
		res.total_errors = v->errs > 12 ? 6 : 0;
		rc = mbe_processAmbe2450Data(s, &res, d, &G_DEC.cur, &G_DEC.prev, &G_DEC.prev_enh);
	} else {
		for (int i = 0; i < 88; i++)
			d[i] = (char)v->bit[i];
		res.total_errors = v->errs;
		rc = mbe_processImbe4400Data(s, &res, d, &G_DEC.cur, &G_DEC.prev, &G_DEC.prev_enh);
	}
	if (rc < 0)
		return false;
	for (int i = 0; i < C4FM_VOC_N; i++)
		pcm[i] = (float)s[i] / 32768.0f;
	return true;
}

#else

bool c4fm_voc_can_decode(void)
{
	return false;
}

void c4fm_voc_decode_reset(void)
{
}

bool c4fm_voc_decode(const struct ysf_voice *v, float pcm[C4FM_VOC_N])
{
	(void)v;
	(void)pcm;
	return false;
}

#endif

//
// Encoder
//

#if defined(C4FM_MBE) && !defined(C4FM_NO_ENC)

static struct {
	mbe_ambe2450_encoder *enc;
	mbe_parms cur;
	mbe_parms prev;
} G_ENC;

bool c4fm_voc_can_encode(void)
{
	return true;
}

bool c4fm_voc_encode_begin(void)
{
	mbe_parms enh;

	if (G_ENC.enc == NULL)
		G_ENC.enc = mbe_ambe2450EncoderAlloc();
	if (G_ENC.enc == NULL)
		return false;
	mbe_ambe2450EncoderReset(G_ENC.enc);
	mbe_initMbeParms(&G_ENC.cur, &G_ENC.prev, &enh);
	return true;
}

bool c4fm_voc_encode(const float pcm[C4FM_VOC_N], uint8_t bit[49])
{
	char d[49];

	if (G_ENC.enc == NULL || mbe_encodeAmbe2450Parms(G_ENC.enc, pcm, d, &G_ENC.cur, &G_ENC.prev) < 0)
		return false;
	mbe_moveMbeParms(&G_ENC.cur, &G_ENC.prev);
	for (int i = 0; i < 49; i++)
		bit[i] = (uint8_t)d[i];
	return true;
}

#else

bool c4fm_voc_can_encode(void)
{
	return false;
}

bool c4fm_voc_encode_begin(void)
{
	return false;
}

bool c4fm_voc_encode(const float pcm[C4FM_VOC_N], uint8_t bit[49])
{
	(void)pcm;
	(void)bit;
	return false;
}

#endif
