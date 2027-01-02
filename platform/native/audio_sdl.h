// SPDX-License-Identifier: GPL-3.0-or-later
//
// SDL2 playback and capture devices for the RX and TX audio pipelines (native target).
//

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct session;

//
// Device lifecycle
//

int audio_sdl_open(uint32_t want_rate, uint32_t *got_rate);
void audio_sdl_attach(struct session *s);
void audio_sdl_close(void);

//
// Capture device lifecycle (TX)
//

int audio_sdl_capture_open(uint32_t want_rate, uint32_t *got_rate);
void audio_sdl_capture_attach(struct session *s);
bool audio_sdl_capture_ok(void);
void audio_sdl_capture_close(void);
// The highest sample since the last call, of both channels, before any filter (2027-01-02: a
// microphone that is open and gives silence was not to be seen). False: no audio has come
bool audio_sdl_capture_peak(float *peak);
const char *audio_sdl_driver(void);	// "pulseaudio", "alsa" ...; "" none open

//
// Devices by name (addition 24): the one the next open uses (NULL or "" the default;
// a device that is gone falls back to the default), the one opened ("" the default; a
// microphone has its name where the sound system tells it),
// and the names there are now
//

#define AUDIO_SDL_NAME_MAX	128

void audio_sdl_set_device(bool capture, const char *name);
const char *audio_sdl_device_opened(bool capture);
size_t audio_sdl_list(bool capture, char names[][AUDIO_SDL_NAME_MAX], size_t max);

//
// Addition 88 (2026-12-24): a client's own sound added to the playback, after the
// session's: fn gets the device's buffer (stereo float, frames at rate) in the audio
// callback, where it must not block, allocate or log. NULL removes it
//

typedef void (*audio_sdl_mix_fn)(float *stereo, size_t frames, uint32_t rate, void *ud);
void audio_sdl_set_mix(audio_sdl_mix_fn fn, void *ud);

//
// Addition 89 (2026-12-24): a client's filter over the captured (mic) audio, before the
// session takes it: fn gets the buffer (mono float, n samples at rate) in the capture
// callback and may change it in place; it must not block, allocate or log. NULL removes it
//

typedef void (*audio_sdl_capture_fn)(float *mono, size_t n, uint32_t rate, void *ud);
void audio_sdl_set_capture_filter(audio_sdl_capture_fn fn, void *ud);
