// SPDX-License-Identifier: GPL-3.0-or-later
//
// C4FM's vocoder both ways (core addition 98, 2027-01-02): mbelib-neo (GPL 2 or later),
// built by tools/mbe-build.sh. Speech is 8 kHz mono, +-1.0, in frames of 20 ms.
//
// Built in when C4FM_MBE is defined; with C4FM_NO_ENC as well, the decoder alone. Without
// it both are not there: the functions fail, call signs and modes work all the same.
//

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "core/ysf_frame.h"

#define C4FM_VOC_N	160		/* samples in a frame */

//
// Decoder: one receiver, the host's main thread
//

bool c4fm_voc_can_decode(void);
void c4fm_voc_decode_reset(void);	/* another over */
bool c4fm_voc_decode(const struct ysf_voice *v, float pcm[C4FM_VOC_N]);

//
// Encoder: one transmitter. Begun on any thread while none encodes, encoding on one
//

bool c4fm_voc_can_encode(void);
bool c4fm_voc_encode_begin(void);	/* another over; false: none, or no memory */
// AMBE+2, V/D mode 2's bits. They tell of the audio up to 10 ms before the frame's end
bool c4fm_voc_encode(const float pcm[C4FM_VOC_N], uint8_t bit[49]);
void c4fm_voc_silence(uint8_t bit[49]);	/* a frame of nothing; built in or not */
