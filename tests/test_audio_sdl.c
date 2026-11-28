// SPDX-License-Identifier: GPL-3.0-or-later
//
// Addition 24: SDL devices by name, on SDL's dummy audio driver: the default when none
// is asked for, a device that is gone falls back to the default, the list
//

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL.h>

#include "platform/native/audio_sdl.h"

static int G_FAILS;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
		G_FAILS++; \
	} \
} while (0)

int main(void)
{
	char names[16][AUDIO_SDL_NAME_MAX];
	uint32_t rate = 0;
	size_t n;

	SDL_setenv("SDL_AUDIODRIVER", "dummy", 1);

	// The list: the dummy driver may list none; never more than asked for
	n = audio_sdl_list(false, names, 16);
	CHECK(n <= 16);
	CHECK(audio_sdl_list(false, names, 0) == 0);

	// The default
	CHECK(audio_sdl_open(48000, &rate) == 0);
	CHECK(rate > 0);
	CHECK(strcmp(audio_sdl_device_opened(false), "") == 0);
	audio_sdl_close();

	// A device that is not there: the default, with the name cleared
	audio_sdl_set_device(false, "no such device 4711");
	rate = 0;
	CHECK(audio_sdl_open(48000, &rate) == 0);
	CHECK(rate > 0);
	CHECK(strcmp(audio_sdl_device_opened(false), "") == 0);
	audio_sdl_close();

	// Back to the default with NULL
	audio_sdl_set_device(false, NULL);
	CHECK(audio_sdl_open(48000, &rate) == 0);
	audio_sdl_close();

	if (G_FAILS != 0) {
		fprintf(stderr, "test_audio_sdl: %d failure(s)\n", G_FAILS);
		return EXIT_FAILURE;
	}
	printf("test_audio_sdl: ok\n");
	return EXIT_SUCCESS;
}
