// SPDX-License-Identifier: GPL-3.0-or-later
//
// RX audio pipeline: decode, volume, mono to L+R, resample, output buffer.
//
// Behaviour as wfview main audioconverter.cpp / audiohandlerqtoutput.cpp,
// wfview is copyright 2017-2026 Elliott H. Liggett (W6EL) and Phil Taylor (M0VSE), GPLv3.
//

#include "core/audio_rx.h"

#include <math.h>
#include <string.h>

#include "core/audio_taper.h"

#define C_RING_MASK	(AUDIO_RX_RING_FRAMES - 1)

// Two channels: the right one counts as silent below -80 dBFS (a single receiver sends
// silence there; a sub receiver's noise lies far above), left on both after it has been
// silent this long; the change is faded over C_FILL_FADE_MS (2026-11-15)
#define C_R_SILENT	1e-4f
#define C_R_QUIET_MS	300u
#define C_FILL_FADE_MS	20u

static size_t ring_fill(const struct audio_rx *a)
{
	return atomic_load_explicit(&a->head, memory_order_acquire) -
		atomic_load_explicit(&a->tail, memory_order_acquire);
}

//
// Write frames (stereo) into the ring, at most up to the target size.
// Returns frames written; the rest is dropped, as a full Qt sink drops it.
//

static size_t ring_write(struct audio_rx *a, const float *src, size_t frames)
{
	const size_t fill = ring_fill(a);
	size_t head = atomic_load_explicit(&a->head, memory_order_relaxed);
	size_t room = a->target_frames > fill ? a->target_frames - fill : 0;
	size_t i;

	if (frames > room)
		frames = room;

	for (i = 0; i < frames; i++) {
		const size_t idx = (head + i) & C_RING_MASK;

		if (src != NULL) {
			a->ring[idx * 2] = src[i * 2];
			a->ring[idx * 2 + 1] = src[i * 2 + 1];
		} else {
			a->ring[idx * 2] = 0.0f;
			a->ring[idx * 2 + 1] = 0.0f;
		}
	}

	atomic_store_explicit(&a->head, head + frames, memory_order_release);
	return frames;
}

void audio_rx_init(struct audio_rx *a, uint32_t dev_rate)
{
	memset(a, 0, sizeof(*a));
	a->dev_rate = dev_rate;
	atomic_init(&a->volume, 255u);
	atomic_init(&a->route, AUDIO_ROUTE_AUTO);
	atomic_init(&a->rx_volume[0], 255u);
	atomic_init(&a->rx_volume[1], 255u);
	atomic_init(&a->gain_pct, 100u);
	atomic_init(&a->underrun, false);
	atomic_init(&a->head, 0);
	atomic_init(&a->tail, 0);
	atomic_init(&a->underruns, 0u);
	atomic_init(&a->tap_w, 0);	/* addition 36 */
	atomic_init(&a->tap_r[0], 0);
	atomic_init(&a->tap_r[1], 0);
	atomic_init(&a->tap_rate, 0u);
}

//
// (Re)configure for a stream; pre-fills half the target with silence
//

int audio_rx_configure(struct audio_rx *a, uint8_t codec, uint32_t rx_rate, uint16_t latency_ms)
{
	if (a->configured)
		audio_rx_stop(a);

	if (audio_decoder_init(&a->dec, codec, rx_rate) != 0)
		return -1;
	if (resampler_init(&a->rs, rx_rate, a->dev_rate, 2) != 0) {
		audio_decoder_free(&a->dec);
		return -1;
	}

	a->latency_ms = latency_ms;
	a->target_frames = (size_t)a->dev_rate * latency_ms / 1000;
	if (a->target_frames > AUDIO_RX_RING_FRAMES)
		a->target_frames = AUDIO_RX_RING_FRAMES;
	a->last_write_ms = 0;
	memset(&a->st, 0, sizeof(a->st));
	// Start as a single receiver (left on both); a sub heard on the right ends it
	a->rx_rate = rx_rate;
	atomic_store(&a->tap_rate, rx_rate);	/* addition 36 */
	a->r_quiet = rx_rate;
	a->fill = 1.0f;

	ring_write(a, NULL, a->target_frames / 2);
	atomic_store(&a->underrun, false);
	a->configured = true;
	return 0;
}

void audio_rx_stop(struct audio_rx *a)
{
	if (!a->configured)
		return;
	audio_decoder_free(&a->dec);
	a->configured = false;
}

void audio_rx_set_volume(struct audio_rx *a, uint8_t volume)
{
	atomic_store(&a->volume, volume);
}

void audio_rx_set_route(struct audio_rx *a, int route)
{
	atomic_store(&a->route, route == AUDIO_ROUTE_MAIN || route == AUDIO_ROUTE_SUB ? route : AUDIO_ROUTE_AUTO);
}

void audio_rx_set_rx_volume(struct audio_rx *a, int rx, uint8_t volume)
{
	if (rx == 0 || rx == 1)
		atomic_store(&a->rx_volume[rx], volume);
}

void audio_rx_set_gain(struct audio_rx *a, unsigned int pct)
{
	atomic_store(&a->gain_pct, pct < 100u ? 100u : pct > 1600u ? 1600u : pct);
}

// The gain and a soft limiter: linear to 0.7 of full scale, then a tanh knee to 1.0, so a
// strong signal with the gain up rounds off instead of clipping hard
static float gain_limit(float x, float g)
{
	const float y = x * g;
	const float a = fabsf(y);

	if (a <= 0.7f)
		return y;
	return copysignf(0.7f + 0.3f * tanhf((a - 0.7f) / 0.3f), y);
}

//
// One received packet
//

void audio_rx_push(struct audio_rx *a, const uint8_t *payload, size_t len, int64_t arrival_ms, int64_t now_ms)
{
	const float vol = AUDIO_TAPER[atomic_load(&a->volume) & 0xffu];
	const float gain_main = vol * AUDIO_TAPER[atomic_load(&a->rx_volume[0]) & 0xffu];
	const float gain_sub = vol * AUDIO_TAPER[atomic_load(&a->rx_volume[1]) & 0xffu];
	const int ch = a->dec.channels;
	size_t frames;
	size_t out_frames;
	size_t i;
	float peak = 0.0f;
	double sq = 0.0;
	int n;

	if (!a->configured || len == 0)
		return;

	// Output-side age check (audiohandlerqtoutput onConverted)
	if ((double)(now_ms - arrival_ms) > a->latency_ms * 1.5) {
		a->st.dropped_old++;
		return;
	}

	n = audio_decode(&a->dec, payload, len, a->decoded, AUDIO_DECODE_MAX_FRAMES);
	if (n <= 0) {
		if (n < 0)
			a->st.decode_errors++;
		return;
	}
	frames = (size_t)n;

	// Levels before volume, on the samples as received
	for (i = 0; i < frames * (size_t)ch; i++) {
		const float v = fabsf(a->decoded[i]);

		if (v > peak)
			peak = v;
		sq += (double)a->decoded[i] * a->decoded[i];
	}
	a->st.peak = peak;
	a->st.rms = (float)sqrt(sq / (double)(frames * (size_t)ch));

	// Addition 36: into the tap, per receiver, before any volume (MAIN left, SUB right;
	// one channel: both)
	{
		size_t w = atomic_load_explicit(&a->tap_w, memory_order_relaxed);

		for (i = 0; i < frames; i++, w++) {
			const float l = a->decoded[i * (size_t)ch];

			a->tap[0][w & (AUDIO_RX_TAP_FRAMES - 1)] = l;
			a->tap[1][w & (AUDIO_RX_TAP_FRAMES - 1)] = ch == 2 ? a->decoded[i * 2 + 1] : l;
		}
		atomic_store_explicit(&a->tap_w, w, memory_order_release);
	}

	// Two channels: main left, sub right (Icom). A right channel silent for C_R_QUIET_MS
	// is a single receiver: left on both. Anything on the right ends it at once
	// (2026-11-15: a single RX was heard on the left only, dual watch was fine)
	if (ch == 2) {
		float rpk = 0.0f;

		for (i = 0; i < frames; i++) {
			const float v = fabsf(a->decoded[i * 2 + 1]);

			if (v > rpk)
				rpk = v;
		}
		if (rpk >= C_R_SILENT)
			a->r_quiet = 0;
		else if (a->r_quiet < a->rx_rate)
			a->r_quiet += (uint32_t)frames;
	}

	// Volume (and each receiver's level, addition 26), then channel conversion to stereo
	{
		const float target = a->r_quiet >= a->rx_rate / 1000u * C_R_QUIET_MS ? 1.0f : 0.0f;
		const int route = atomic_load(&a->route);
		const float step = 1000.0f / ((float)a->rx_rate * (float)C_FILL_FADE_MS);

		for (i = 0; i < frames; i++) {
			if (ch == 1) {
				const float v = a->decoded[i] * gain_main;

				a->stereo[i * 2] = v;
				a->stereo[i * 2 + 1] = v;
			} else if (route != AUDIO_ROUTE_AUTO) {
				// One receiver on both sides (the menu): main left, sub right
				const float v = a->decoded[i * 2 + (route == AUDIO_ROUTE_SUB ? 1 : 0)] *
					(route == AUDIO_ROUTE_SUB ? gain_sub : gain_main);

				a->stereo[i * 2] = v;
				a->stereo[i * 2 + 1] = v;
			} else {
				const float l = a->decoded[i * 2] * gain_main;
				const float r = a->decoded[i * 2 + 1] * gain_sub;

				if (a->fill < target)
					a->fill = a->fill + step > target ? target : a->fill + step;
				else if (a->fill > target)
					a->fill = a->fill - step < target ? target : a->fill - step;
				a->stereo[i * 2] = l;
				a->stereo[i * 2 + 1] = r + (l - r) * a->fill;
			}
		}
	}

	// The output gain (2026-12-12), soft limited; 100 % leaves the samples as they are
	{
		const unsigned int pct = atomic_load(&a->gain_pct);

		if (pct > 100u) {
			const float g = (float)pct / 100.0f;

			for (i = 0; i < frames * 2; i++)
				a->stereo[i] = gain_limit(a->stereo[i], g);
		}
	}

	out_frames = resampler_process(&a->rs, a->stereo, frames, a->resampled,
			sizeof(a->resampled) / sizeof(a->resampled[0]) / 2);

	// Underrun recovery: re-prime with up to half the buffer of silence
	if (atomic_exchange(&a->underrun, false)) {
		const size_t fill = ring_fill(a);
		const size_t room = a->target_frames > fill ? a->target_frames - fill : 0;
		const size_t half = a->target_frames / 2;

		ring_write(a, NULL, half < room ? half : room);
	}

	// Latency estimate: 0.8 previous + 0.2 (time since last write + buffered)
	{
		const int pipeline = a->last_write_ms != 0 ? (int)(now_ms - a->last_write_ms) : 0;
		const int dev = (int)(ring_fill(a) * 1000 / a->dev_rate);

		a->st.latency_ms = (int)((double)a->st.latency_ms * 0.8 + (double)(pipeline + dev) * 0.2);
	}

	i = ring_write(a, a->resampled, out_frames);
	if (i < out_frames)
		a->st.overrun_frames += (uint32_t)(out_frames - i);

	a->last_write_ms = now_ms;
}

void audio_rx_get_stats(const struct audio_rx *a, struct audio_rx_stats *out)
{
	*out = a->st;
	out->underruns = atomic_load(&a->underruns);
}

//
// Device callback: copy out, silence on underrun (no allocation, no locks)
//

void audio_rx_read(struct audio_rx *a, float *out, size_t frames)
{
	const size_t head = atomic_load_explicit(&a->head, memory_order_acquire);
	size_t tail = atomic_load_explicit(&a->tail, memory_order_relaxed);
	const size_t avail = head - tail;
	const size_t n = frames < avail ? frames : avail;
	size_t i;

	for (i = 0; i < n; i++) {
		const size_t idx = (tail + i) & C_RING_MASK;

		out[i * 2] = a->ring[idx * 2];
		out[i * 2 + 1] = a->ring[idx * 2 + 1];
	}
	for (; i < frames; i++) {
		out[i * 2] = 0.0f;
		out[i * 2 + 1] = 0.0f;
	}

	atomic_store_explicit(&a->tail, tail + n, memory_order_release);

	if (n < frames && !atomic_load_explicit(&a->underrun, memory_order_relaxed)) {
		atomic_store_explicit(&a->underrun, true, memory_order_relaxed);
		atomic_fetch_add_explicit(&a->underruns, 1u, memory_order_relaxed);
	}
}

//
// Addition 36: the tap's reader side (the app's decoder), one reader per receiver
//

size_t audio_rx_tap_read(struct audio_rx *a, int rx, float *out, size_t max)
{
	size_t w;
	size_t r;
	size_t n;

	if (rx < 0 || rx > 1 || out == NULL)
		return 0;
	w = atomic_load_explicit(&a->tap_w, memory_order_acquire);
	r = atomic_load_explicit(&a->tap_r[rx], memory_order_relaxed);
	if (w - r > AUDIO_RX_TAP_FRAMES)
		r = w - AUDIO_RX_TAP_FRAMES;	/* fell behind: the oldest are gone */
	n = w - r < max ? w - r : max;
	for (size_t i = 0; i < n; i++)
		out[i] = a->tap[rx][(r + i) & (AUDIO_RX_TAP_FRAMES - 1)];
	atomic_store_explicit(&a->tap_r[rx], r + n, memory_order_relaxed);
	return n;
}

uint32_t audio_rx_tap_rate(struct audio_rx *a)
{
	return atomic_load(&a->tap_rate);
}
