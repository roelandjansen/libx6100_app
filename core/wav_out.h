// SPDX-License-Identifier: GPL-3.0-or-later
//
// A WAV file written as the audio comes (core addition 101, 2027-01-03): mono, 16 bit, with a
// line of text in it. Under a name of its own until it is complete.
//

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

struct wav_out {
	FILE *f;
	char path[280];
	char part[288];			// the name until it is complete
	uint32_t frames;
	bool failed;
};

bool wav_out_open(struct wav_out *w, const char *path, uint32_t rate);
void wav_out_write(struct wav_out *w, const float *in, size_t n);	// +-1.0
// The sizes filled in and the file given its name; false: nothing is left of it
bool wav_out_close(struct wav_out *w, const char *comment);
