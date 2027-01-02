// SPDX-License-Identifier: GPL-3.0-or-later
//
// C4FM receive (core addition 96, 2027-01-02): Yaesu System Fusion heard through the rig's FM
// receiver. The audio of MAIN or SUB, in FM, goes through ysf_demod.h (symbols) and
// ysf_frame.h (call signs, voice bits); the vocoder (c4fm_voc.h) makes speech of them,
// played in place of the receiver's audio while a C4FM signal is there. Between signals the
// receiver is heard as always: analog FM on the same channel works as before.
//
// The vocoder is built in when C4FM_MBE is defined (tools/mbe-build.sh makes the archive);
// else c4fm_has_voice() is false: call signs, modes and the heard list, no speech.
//
// The host gives what is its own through struct c4fm_host and calls c4fm_feed() each pass;
// its audio layer calls c4fm_audio_mix() from the playback callback while
// c4fm_host.audio_hook(true) is in force. Runs beside FreeDV (fdv.h), on either receiver.
//

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#define C4FM_CALL_MAX	11
#define C4FM_HEARD_MAX	50

//
// What the host provides
//

struct c4fm_host {
	void (*rx_mute)(int rx, bool on, void *ud);	// the receiver's own audio off while C4FM is there
	void (*audio_hook)(bool on, void *ud);		// c4fm_audio_mix in or out
	void (*log)(const char *msg, void *ud);		// a line for the log, or NULL
	void *ud;
};

struct c4fm_status {
	bool running;
	int rx;				// 0 MAIN, 1 SUB
	bool audio;			// audio of the receiver reaches the decoder
	float level_db;			// its level, dB under full scale (RMS)
	bool is_if;			// it is the 12 kHz IF, not the FM audio
	bool opus;			// it came as Opus: at a low bit rate nothing is left to decode

	//
	// The signal
	//
	bool sync;			// a C4FM signal now
	float ber;			// % of its bits wrong
	char mode[8];			// "DN", "VW", "V/D1", "DATA", or ""
	bool voice;			// that mode carries speech
	int dgid;			// DG-ID
	bool voip;			// came over the internet

	//
	// How cleanly it came in, without the equalizer, over some frames (addition 97); from the
	// 12 kHz IF only, 0 else
	//
	float dev_hz;			// the outer symbols' deviation, nominal 2700
	float err_pct;			// % of the way to a wrong symbol, RMS: under 30 is good
	bool inverted;			// upside down

	//
	// The last over's call signs, "" not known; kept after it until the next
	//
	char src[C4FM_CALL_MAX];
	char dst[C4FM_CALL_MAX];	// "" for all (**********)
	char down[C4FM_CALL_MAX];	// the repeater
	char up[C4FM_CALL_MAX];
	uint32_t overs;			// since RECEIVE
	uint32_t heard_seq;		// changes with every change of the heard list
	int rec_s;			// c4fm_record(): seconds to go, 0 none
};

//
// Set-up
//

void c4fm_init(const struct c4fm_host *host);	// before anything else; the struct is copied
bool c4fm_has_voice(void);			// built with the vocoder
void c4fm_shutdown(void);			// at exit

//
// Receive
//

int c4fm_start(int rx);				// on MAIN (0) or SUB (1)
void c4fm_stop(void);
// Each pass: the chosen receiver's audio (mono, +-1.0) at its rate, and its AF 0-255 with
// 0 for muted (the speech follows it as the receiver's audio would)
void c4fm_feed(const float *rx, size_t n, uint32_t rate, int af);
void c4fm_get(struct c4fm_status *out);

// A recording of what the decoder gets (addition 101), to find out why a signal is not read: a WAV
// at the rig audio's rate, complete after so many seconds of it or with c4fm_stop(). It starts
// with the next audio; in the file a line with the codec, the time it took and when it was in sync
bool c4fm_record(const char *path, int seconds);	// false: no receive, or one goes on

// C4FM needs FM: true and a short warning in out for any other mode; an unknown one (NULL,
// ""): no warning
bool c4fm_mode_warning(const char *mode, char *out, size_t n);

// The RX codec of the connection (session_info.rx_codec), any time: for c4fm_status.opus
void c4fm_set_codec(uint8_t codec);

//
// Heard: every over with a call sign, newest first; kept until the program ends
//

struct c4fm_heard {
	time_t at;			// the over's start
	char call[C4FM_CALL_MAX];
	char mode[8];
	char via[C4FM_CALL_MAX];	// the repeater, "" direct
	uint32_t ms;			// how long so far
	bool now;			// still going
};

int c4fm_heard_count(void);
bool c4fm_heard_get(int i, struct c4fm_heard *out);
void c4fm_heard_clear(void);

//
// From the host's playback callback (any thread), while the hook is in
//

void c4fm_audio_mix(float *stereo, size_t frames, uint32_t rate);	// the speech added
