// SPDX-License-Identifier: GPL-3.0-only
//
// One frame of Yaesu System Fusion, C4FM (core addition 96, 2027-01-02): 480 symbols, 100 ms:
// the sync (20), the FICH (100: what kind of frame, which of the over) and 360 of voice and
// data. In: the symbols as received (soft, nominal +-1 and +-3). Out: the FICH, the call
// signs as they come (spread over the frames of an over) and the voice frames' bits for the
// vocoder (c4fm.h). No audio here.
//
// From existing open source code, made C and soft-decision here:
// - the frame layout, the interleaving and the voice bits from DSDcc's ysf.cpp,
//   Copyright (C) 2016 Edouard Griffiths, F4EXB (GPL version 3, hence this file's licence)
// - the FICH's fields, the convolutional code and the CRC from MMDVMHost,
//   Copyright (C) 2009-2025 Jonathan Naylor, G4KLX (GPL version 2 or later)
//

#pragma once

#include <stdbool.h>
#include <stdint.h>

#define YSF_SYNC_SYMS	20
#define YSF_FICH_SYMS	100
#define YSF_FRAME_SYMS	480
#define YSF_CALL_MAX	11	/* 10 characters */
#define YSF_VOICE_MAX	5	/* voice frames (20 ms) in a frame */

extern const int8_t ysf_sync[YSF_SYNC_SYMS];	/* the sync as levels, +-1 and +-3 */

//
// The FICH
//

enum ysf_fi {
	YSF_FI_HEADER,
	YSF_FI_COMM,
	YSF_FI_TERM,
	YSF_FI_TEST,
};

enum ysf_dt {
	YSF_DT_VD1,		/* V/D mode 1 */
	YSF_DT_DATA,		/* data, no voice */
	YSF_DT_VD2,		/* V/D mode 2: DN, what nearly everyone uses */
	YSF_DT_VW,		/* voice full rate: VW */
};

struct ysf_fich {
	uint8_t fi;		/* enum ysf_fi */
	uint8_t cm;		/* call mode: 0 group, 1 radio ID, 3 individual */
	uint8_t bn;		/* block number, block total */
	uint8_t bt;
	uint8_t fn;		/* frame number, frame total */
	uint8_t ft;
	uint8_t dt;		/* enum ysf_dt */
	bool voip;		/* over the internet (a room, a reflector) */
	uint8_t dgid;		/* DG-ID, 0-99 */
};

//
// The voice: the vocoder's parameters, error corrected
//

enum ysf_voice_kind {
	YSF_VOICE_AMBE49,	/* V/D mode 2: 49 bits, AMBE+2 2450 bit/s */
	YSF_VOICE_AMBE72,	/* V/D mode 1: 72 bits with their own FEC */
	YSF_VOICE_IMBE88,	/* VW: 88 bits, IMBE 4400 bit/s */
};

struct ysf_voice {
	enum ysf_voice_kind kind;
	uint8_t bit[88];
	int errs;		/* bits corrected */
};

//
// A receiver: what the frames of an over tell together
//

struct ysf_frame_rx {
	bool have;		/* a FICH read, or taken to follow the one before */
	struct ysf_fich fich;
	bool sub_header;	/* VW: the first frame after the header carries data */

	//
	// The over's call signs, "" not read yet
	//
	char dst[YSF_CALL_MAX];
	char src[YSF_CALL_MAX];
	char down[YSF_CALL_MAX];
	char up[YSF_CALL_MAX];
};

struct ysf_frame {
	bool fich_ok;		/* this frame's FICH read */
	struct ysf_fich fich;	/* valid with have (struct ysf_frame_rx) */
	int fich_errs;		/* of its 200 bits, corrected */
	int voice_n;
	struct ysf_voice voice[YSF_VOICE_MAX];
	bool src_new;		/* the caller's call sign was in this frame */
};

void ysf_frame_reset(struct ysf_frame_rx *r);	/* a new over */
// One frame; sym from the sync on. False: no FICH, and none to go on from
bool ysf_frame_decode(struct ysf_frame_rx *r, const float sym[YSF_FRAME_SYMS], struct ysf_frame *out);

const char *ysf_mode_name(const struct ysf_fich *f);	/* "DN", "VW", "V/D1", "DATA" */

//
// The codes (the test makes frames with them)
//

uint16_t ysf_crc16(const uint8_t *p, int n);
uint32_t ysf_golay24(uint16_t data12);			/* the 24-bit code word */
bool ysf_pn(int i);					/* the whitening sequence's bit i, 0-511 */
int ysf_fich_pos(int sym);				/* interleaving: where symbol sym goes */
int ysf_fich_errs(const float sym[YSF_FRAME_SYMS]);	/* can this frame be read: bits of its FICH corrected, -1 no */
int ysf_dch_pos(int sym);
