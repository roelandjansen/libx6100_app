// SPDX-License-Identifier: GPL-3.0-or-later
//
// SDL2 playback and capture devices (native target).
//
// Playback float32 stereo. The callback only copies from the session ring
// (session_audio_read): no allocation, no locks, no logging.
//

#include "platform/native/audio_sdl.h"

#include <math.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>

#include <SDL.h>

#include "core/session.h"

//
// Addition 24 (2026-11-28): devices by name. [0] playback, [1] capture: the name asked
// for ("" the default) and the one opened ("" the default, also after a fall-back; the
// microphone's name where it is known, 2027-01-02)
//

static char G_WANT[2][AUDIO_SDL_NAME_MAX];
static char G_USED[2][AUDIO_SDL_NAME_MAX];

void audio_sdl_set_device(bool capture, const char *name)
{
	SDL_strlcpy(G_WANT[capture ? 1 : 0], name != NULL ? name : "", AUDIO_SDL_NAME_MAX);
}

const char *audio_sdl_device_opened(bool capture)
{
	return G_USED[capture ? 1 : 0];
}

size_t audio_sdl_list(bool capture, char names[][AUDIO_SDL_NAME_MAX], size_t max)
{
	size_t n = 0;
	int count;

	if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
		return 0;
	count = SDL_GetNumAudioDevices(capture ? 1 : 0);
	for (int i = 0; i < count && n < max; i++) {
		const char *name = SDL_GetAudioDeviceName(i, capture ? 1 : 0);

		if (name != NULL && name[0] != '\0')
			SDL_strlcpy(names[n++], name, AUDIO_SDL_NAME_MAX);
	}
	SDL_QuitSubSystem(SDL_INIT_AUDIO);
	return n;
}

// The device asked for; the default when there is none or it is gone (unplugged)
// The microphone that "the default" means, by its name (2027-01-02). Asked for the default, a
// Linux sound server gives the source it holds for that, or the one it remembers for this
// program: that can be a loudspeaker's monitor, so silence, while the microphone works in
// another program. SDL's list has no monitors: a default that is not in it gives way to the
// first that is. NULL: the system's own choice (no name known, nothing in the list)
static const char *default_mic(char *name)
{
#if SDL_VERSION_ATLEAST(2, 24, 0)
	const int count = SDL_GetNumAudioDevices(1);
	const char *first = count > 0 ? SDL_GetAudioDeviceName(0, 1) : NULL;
	const char *drv = SDL_GetCurrentAudioDriver();
	bool listed = false;
	SDL_AudioSpec spec;
	char *def = NULL;
	const int rc = SDL_GetDefaultAudioInfo(&def, &spec, 1);

	// A sound server whose default is a monitor: an error (pulseaudio), or another name
	// (pipewire). Other drivers (alsa) do not know a default's name
	if ((rc != 0 || def == NULL) && (drv == NULL || (SDL_strcmp(drv, "pulseaudio") != 0 && SDL_strcmp(drv, "pipewire") != 0)))
		return NULL;
	SDL_strlcpy(name, rc == 0 && def != NULL ? def : "", AUDIO_SDL_NAME_MAX);
	SDL_free(def);
	if (SDL_strcmp(name, "System default") == 0)
		return NULL;		/* sdl2-compat: SDL3 takes no monitor for it */
	for (int i = 0; i < count && !listed; i++) {
		const char *d = SDL_GetAudioDeviceName(i, 1);

		listed = d != NULL && SDL_strcmp(d, name) == 0;
	}
	if (listed)
		return name;
	if (first == NULL)
		return NULL;
	fprintf(stderr, "SDL capture: the default input (%s) is no microphone, \"%s\" used\n",
		name[0] != '\0' ? name : "a monitor", first);
	SDL_strlcpy(name, first, AUDIO_SDL_NAME_MAX);
	return name;
#else
	(void)name;
	return NULL;
#endif
}

static SDL_AudioDeviceID open_device(bool capture, const SDL_AudioSpec *want, SDL_AudioSpec *have)
{
	const int c = capture ? 1 : 0;
	SDL_AudioDeviceID id = 0;

	G_USED[c][0] = '\0';
	if (G_WANT[c][0] != '\0') {
		id = SDL_OpenAudioDevice(G_WANT[c], c, want, have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
		if (id != 0) {
			SDL_strlcpy(G_USED[c], G_WANT[c], AUDIO_SDL_NAME_MAX);
			return id;
		}
		fprintf(stderr, "SDL %s \"%s\": %s, using the default\n", capture ? "capture" : "playback",
			G_WANT[c], SDL_GetError());
	}
	if (capture) {
		char name[AUDIO_SDL_NAME_MAX];
		const char *mic = default_mic(name);

		if (mic != NULL && (id = SDL_OpenAudioDevice(mic, 1, want, have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE)) != 0) {
			SDL_strlcpy(G_USED[c], mic, AUDIO_SDL_NAME_MAX);
			return id;
		}
	}
	return SDL_OpenAudioDevice(NULL, c, want, have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
}

static SDL_AudioDeviceID G_DEV;
static _Atomic(struct session *) G_SESSION;

// Addition 88 (2026-12-24): a client's own sound mixed in after the session's (wfba2's
// FreeDV speech); set before the device opens or while it is paused
static audio_sdl_mix_fn G_MIX;
static void *G_MIX_UD;
static uint32_t G_RATE;

static void callback(void *ud, Uint8 *stream, int len)
{
	struct session *s = atomic_load_explicit(&G_SESSION, memory_order_acquire);
	const size_t frames = (size_t)len / (2 * sizeof(float));

	(void)ud;
	session_audio_read(s, (float *)(void *)stream, frames);
	if (G_MIX != NULL)
		G_MIX((float *)(void *)stream, frames, G_RATE, G_MIX_UD);
}

void audio_sdl_set_mix(audio_sdl_mix_fn fn, void *ud)
{
	if (G_DEV != 0)
		SDL_LockAudioDevice(G_DEV);
	G_MIX = fn;
	G_MIX_UD = ud;
	if (G_DEV != 0)
		SDL_UnlockAudioDevice(G_DEV);
}

//
// Open the device (audio_sdl_set_device, else the default), paused; returns 0 and the actual rate
//

int audio_sdl_open(uint32_t want_rate, uint32_t *got_rate)
{
	SDL_AudioSpec want;
	SDL_AudioSpec have;

	if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
		fprintf(stderr, "SDL audio init: %s\n", SDL_GetError());
		return -1;
	}

	SDL_zero(want);
	want.freq = (int)want_rate;
	want.format = AUDIO_F32SYS;
	want.channels = 2;
	want.samples = 512;
	want.callback = callback;

	atomic_store(&G_SESSION, NULL);
	G_DEV = open_device(false, &want, &have);
	if (G_DEV == 0) {
		fprintf(stderr, "SDL open audio: %s\n", SDL_GetError());
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
		return -1;
	}

	*got_rate = (uint32_t)have.freq;
	G_RATE = *got_rate;
	return 0;
}

//
// Start playback from session s
//

void audio_sdl_attach(struct session *s)
{
	atomic_store_explicit(&G_SESSION, s, memory_order_release);
	SDL_PauseAudioDevice(G_DEV, 0);
}

//
// Stop and close; afterwards the callback no longer touches the session
//

void audio_sdl_close(void)
{
	if (G_DEV != 0) {
		SDL_PauseAudioDevice(G_DEV, 1);
		SDL_CloseAudioDevice(G_DEV);
		G_DEV = 0;
	}
	atomic_store(&G_SESSION, NULL);
	SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

//
// SDL2 capture device for the TX audio pipeline: float32, one channel of two, the
// callback only copies into the session TX ring (tx_capture_write)
//

static SDL_AudioDeviceID G_CAP;
static _Atomic(struct session *) G_CAP_SESSION;

// Addition 89 (2026-12-24): a client's filter over the captured audio before the session
// takes it (wfba2's FreeDV RADE transmit puts its modem audio in place of the mic)
static audio_sdl_capture_fn G_CAP_FILTER;
static void *G_CAP_FILTER_UD;
static uint32_t G_CAP_RATE;

// 2027-01-02: both channels taken and the louder one used. Mixed to mono by the sound server, a
// built-in pair of microphones in opposite phase gave silence
static float G_CAP_SQ[2];		/* each channel's power, followed */
static int G_CAP_CH;			/* the one used */
static _Atomic float G_CAP_PEAK;		/* since audio_sdl_capture_peak(); below 0: nothing came */

static void louder_channel(float *x, size_t frames)
{
	const float a = 1.0f / 9600.0f;		/* 200 ms */
	float peak = 0.0f;

	for (size_t i = 0; i < frames; i++) {
		G_CAP_SQ[0] += a * (x[2 * i] * x[2 * i] - G_CAP_SQ[0]);
		G_CAP_SQ[1] += a * (x[2 * i + 1] * x[2 * i + 1] - G_CAP_SQ[1]);
	}
	for (size_t i = 0; i < 2 * frames; i++)
		peak = fmaxf(peak, fabsf(x[i]));
	if (peak > atomic_load_explicit(&G_CAP_PEAK, memory_order_relaxed))
		atomic_store_explicit(&G_CAP_PEAK, peak, memory_order_relaxed);
	// Changed only when the other is 6 dB louder: no hopping between two that are alike
	if (G_CAP_SQ[1 - G_CAP_CH] > 4.0f * G_CAP_SQ[G_CAP_CH] + 1e-9f)
		G_CAP_CH = 1 - G_CAP_CH;
	for (size_t i = 0; i < frames; i++)
		x[i] = x[2 * i + (size_t)G_CAP_CH];
}

static void capture_callback(void *ud, Uint8 *stream, int len)
{
	struct session *s = atomic_load_explicit(&G_CAP_SESSION, memory_order_acquire);
	const size_t n = (size_t)len / (2 * sizeof(float));

	(void)ud;
	louder_channel((float *)(void *)stream, n);
	if (G_CAP_FILTER != NULL)
		G_CAP_FILTER((float *)(void *)stream, n, G_CAP_RATE, G_CAP_FILTER_UD);
	tx_capture_write(s, (const float *)(const void *)stream, n, 1);
}

void audio_sdl_set_capture_filter(audio_sdl_capture_fn fn, void *ud)
{
	if (G_CAP != 0)
		SDL_LockAudioDevice(G_CAP);
	G_CAP_FILTER = fn;
	G_CAP_FILTER_UD = ud;
	if (G_CAP != 0)
		SDL_UnlockAudioDevice(G_CAP);
}

//
// Open the capture device (as playback), paused; returns 0 and the actual rate
//

int audio_sdl_capture_open(uint32_t want_rate, uint32_t *got_rate)
{
	SDL_AudioSpec want;
	SDL_AudioSpec have;

	if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
		fprintf(stderr, "SDL audio init: %s\n", SDL_GetError());
		return -1;
	}

	SDL_zero(want);
	want.freq = (int)want_rate;
	want.format = AUDIO_F32SYS;
	want.channels = 2;	/* a mono one comes as two alike */
	want.samples = 480;
	want.callback = capture_callback;

	atomic_store(&G_CAP_SESSION, NULL);
	G_CAP_SQ[0] = G_CAP_SQ[1] = 0.0f;
	atomic_store(&G_CAP_PEAK, -1.0f);
	G_CAP_CH = 0;
	G_CAP = open_device(true, &want, &have);
	if (G_CAP == 0) {
		fprintf(stderr, "SDL open capture: %s\n", SDL_GetError());
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
		return -1;
	}

	*got_rate = (uint32_t)have.freq;
	G_CAP_RATE = *got_rate;
	return 0;
}

void audio_sdl_capture_attach(struct session *s)
{
	atomic_store_explicit(&G_CAP_SESSION, s, memory_order_release);
	SDL_PauseAudioDevice(G_CAP, 0);
}

//
// True while the capture device runs (false after unplug / failure)
//

bool audio_sdl_capture_ok(void)
{
	return G_CAP != 0 && SDL_GetAudioDeviceStatus(G_CAP) == SDL_AUDIO_PLAYING;
}

void audio_sdl_capture_close(void)
{
	if (G_CAP != 0) {
		SDL_PauseAudioDevice(G_CAP, 1);
		SDL_CloseAudioDevice(G_CAP);
		G_CAP = 0;
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
	}
	atomic_store(&G_CAP_SESSION, NULL);
}

bool audio_sdl_capture_peak(float *peak)
{
	const float p = atomic_exchange_explicit(&G_CAP_PEAK, -1.0f, memory_order_relaxed);

	*peak = p > 0.0f ? p : 0.0f;
	return p >= 0.0f;
}

const char *audio_sdl_driver(void)
{
	const char *d = SDL_GetCurrentAudioDriver();

	return d != NULL ? d : "";
}
