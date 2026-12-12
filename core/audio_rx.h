// SPDX-License-Identifier: GPL-3.0-or-later
//
// RX audio pipeline: decode, volume, mono to L+R, resample, output buffer.
//
// Writer side runs on the session network thread, reader side in the
// audio device callback. The ring is lock-free single-producer /
// single-consumer and keeps its storage for the session lifetime, so a
// stream reconfiguration on the writer side never races the reader.
//
// Output buffer behaviour as wfview main src/audio/audiohandlerqtoutput.cpp:
// target size = latency, half pre-filled with silence on start, refilled
// with up to half on the first write after an underrun, late packets
// (> 1.5 x latency since arrival) dropped,
// wfview is copyright 2017-2026 Elliott H. Liggett (W6EL) and Phil Taylor (M0VSE), GPLv3.
//

#pragma once

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/audio_decode.h"
#include "core/resample.h"

#define AUDIO_RX_RING_FRAMES	(1u << 17)	// 2.7 s at 48 kHz, power of two
#define AUDIO_RX_TAP_FRAMES	(1u << 15)	// addition 36: the tap, 0.7 s at 48 kHz, power of two

struct audio_rx_stats {
	float peak;
	float rms;
	int latency_ms;
	uint32_t underruns;
	uint32_t overrun_frames;
	uint32_t dropped_old;
	uint32_t decode_errors;
};

struct audio_rx {

	//
	// Writer side (network thread)
	//
	bool configured;
	struct audio_decoder dec;
	struct resampler rs;
	uint32_t dev_rate;
	uint16_t latency_ms;
	size_t target_frames;
	int64_t last_write_ms;

	//
	// Two channels (Icom: main left, sub right): a right channel silent for a while (a
	// single receiver) gets the left one too, so a single RX is heard on both sides
	//
	uint32_t rx_rate;
	uint32_t r_quiet;		// frames the right channel has been silent
	float fill;			// 0 left / right as received .. 1 left on both, ramped
	atomic_int route;		// AUDIO_ROUTE_*: auto, or one receiver on both sides
	float decoded[AUDIO_DECODE_MAX_FRAMES * 2];
	float stereo[AUDIO_DECODE_MAX_FRAMES * 2];
	float resampled[AUDIO_DECODE_MAX_FRAMES * 2 * 8];

	//
	// Shared
	//
	atomic_uint volume;		// 0..255 index into AUDIO_TAPER
	atomic_uint rx_volume[2];	// addition 26: MAIN (left), SUB (right), 0..255 into AUDIO_TAPER
	atomic_uint gain_pct;		// 2026-12-12: output gain after the volume, 100-1600 %, soft limited
	atomic_bool underrun;
	atomic_size_t head;		// written frames (writer)
	atomic_size_t tail;		// read frames (reader)
	atomic_uint underruns;
	float ring[AUDIO_RX_RING_FRAMES * 2];

	//
	// Addition 36: the received audio per receiver (MAIN left, SUB right; one channel:
	// both), at the stream rate, before any volume or mute: for a decoder in the app
	//
	float tap[2][AUDIO_RX_TAP_FRAMES];
	atomic_size_t tap_w;		// frames written (writer)
	atomic_size_t tap_r[2];		// frames read, per receiver (reader)
	atomic_uint tap_rate;		// the stream rate, 0 not configured

	//
	// Stats (writer side)
	//
	struct audio_rx_stats st;
};

//
// Lifecycle (network thread)
//

void audio_rx_init(struct audio_rx *a, uint32_t dev_rate);
int audio_rx_configure(struct audio_rx *a, uint8_t codec, uint32_t rx_rate, uint16_t latency_ms);
void audio_rx_stop(struct audio_rx *a);

//
// Writer (network thread)
//

void audio_rx_push(struct audio_rx *a, const uint8_t *payload, size_t len, int64_t arrival_ms, int64_t now_ms);
void audio_rx_get_stats(const struct audio_rx *a, struct audio_rx_stats *out);

//
// Reader (device callback): always fills frames stereo floats
//

void audio_rx_read(struct audio_rx *a, float *out, size_t frames);

//
// Controls (any thread)
//

void audio_rx_set_volume(struct audio_rx *a, uint8_t volume);

// Two channels (Icom: main left, sub right; 2026-11-15): AUDIO_ROUTE_AUTO as received, a
// silent right channel (single receiver) getting the left one; MAIN / SUB: that receiver
// on both sides
#define AUDIO_ROUTE_AUTO	0
#define AUDIO_ROUTE_MAIN	1
#define AUDIO_ROUTE_SUB		2
void audio_rx_set_route(struct audio_rx *a, int route);

// Addition 26 (2026-11-28): each receiver's own level on top of the volume, 0..255 as
// the volume (0 mutes it): MAIN the left channel, SUB the right; a single receiver on
// both sides and a one-channel stream take MAIN's
void audio_rx_set_rx_volume(struct audio_rx *a, int rx, uint8_t volume);

// Output gain after the volume (2026-12-12: the rigs' LAN audio peaked some 30 dB under
// full scale): 100-1600 % (0 to +24 dB), with a soft limiter over 0.7 of full scale
void audio_rx_set_gain(struct audio_rx *a, unsigned int pct);

// Addition 36: the received audio of a receiver (0 MAIN, 1 SUB) since the last call, at
// most max samples at audio_rx_tap_rate; one reader per receiver. Older than the tap
// holds (0.7 s at 48 kHz) is skipped
size_t audio_rx_tap_read(struct audio_rx *a, int rx, float *out, size_t max);
uint32_t audio_rx_tap_rate(struct audio_rx *a);
