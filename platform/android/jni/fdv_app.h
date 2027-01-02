// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Android app as the host of FreeDV RADE (core addition 91) and FreeDV Reporter
// (core addition 92), 2026-12-24, and of C4FM receive (core addition 96), 2027-01-02: PTT and the receiver's mute through the session, the
// speech and the modem through the AAudio callbacks, the receiver's audio from the
// session's RX tap, the Android log.
//

#pragma once

#include <stdbool.h>

struct session;

void fdv_app_init(void);			// once, on the render thread before the UI
void fdv_app_set_session(struct session *s);	// the session in use, or NULL (before a disconnect)
void fdv_app_pass(void);			// each render pass
int fdv_app_ptt(void *ctx, int on);		// the UI's PTT: RADE while TX RADE is on, else the voice PTT
