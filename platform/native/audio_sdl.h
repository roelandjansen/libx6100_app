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

//
// Devices by name (addition 24): the one the next open uses (NULL or "" the default;
// a device that is gone falls back to the default), the one opened ("" the default),
// and the names there are now
//

#define AUDIO_SDL_NAME_MAX	128

void audio_sdl_set_device(bool capture, const char *name);
const char *audio_sdl_device_opened(bool capture);
size_t audio_sdl_list(bool capture, char names[][AUDIO_SDL_NAME_MAX], size_t max);
