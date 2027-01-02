// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Android app as the host of FreeDV RADE (core addition 91), FreeDV Reporter (core
// addition 92), 2026-12-24, and C4FM both ways (core additions 96 and 98), 2027-01-02: PTT,
// the receiver's mute and mode through the session, the speech and the modem through the
// AAudio callbacks, the receiver's audio from the session's RX tap, the Android log.
//
// The render thread only.
//

#pragma once

#include <stdbool.h>

struct session;

void fdv_app_init(void);			// once, before the UI
void fdv_app_set_session(struct session *s);	// the session in use, or NULL (before a disconnect)
void fdv_app_replace_session(void);		// before the old one's disconnect, where another follows
void fdv_app_set_latency(int ms);		// the rig's TX audio buffer (profile.tx_latency)
void fdv_app_pass(void);			// each render pass
bool fdv_app_busy(void);			// passes needed without a screen too
void fdv_app_screen_gone(void);			// the screen or the focus lost
int fdv_app_ptt(void *ctx, int on);		// the UI's PTT: RADE, C4FM or the voice
