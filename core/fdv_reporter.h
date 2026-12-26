// SPDX-License-Identifier: GPL-3.0-or-later
//
// FreeDV Reporter (core addition 92, 2026-12-24; from wfba2, where it started): the
// station listed on qso.freedv.org while FreeDV receive (core/fdv.h) runs.
//
// The protocol is freedv-backend's (FreeDVReporter, BSD-2) against the server at
// bitbucket.org/tmiw/freedv-reporter: socket.io (Engine.IO 4) over a plain websocket,
// ws://qso.freedv.org:80/socket.io/?EIO=4&transport=websocket. It connects with role
// "report_wo" (a station without a viewer, as ezDV): call sign, grid square, software;
// then freq_change (the receiver's frequency and USB / LSB), tx_report (RADEV1 / RADEV2,
// transmitting) and an rx_report for each call sign decoded with its SNR.
//
// Connected while enabled, FreeDV receive runs, the host gives a frequency (a rig is
// connected; 2026-12-26) and the call sign (fdv_callsign) and grid
// are set; a thread of its own does the network, so the caller never waits on it.
// Plain POSIX sockets: Linux, macOS and Android alike.
//

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

//
// The state, for the host's display
//

enum fdvr_state {
	FDVR_OFF,		// not enabled
	FDVR_IDLE,		// enabled, but waiting for receive, a rig, the call sign or the grid
	FDVR_CONNECTING,
	FDVR_ON,		// reporting
	FDVR_FAILED,		// no connection or refused; again later
};

struct fdvr_status {
	enum fdvr_state state;
	char note[112];		// one line: what it does or why not
};

//
// Settings (the host's main thread)
//

void fdvr_set_software(const char *software);	// e.g. "wfba2 1a2b3c4", listed by the server
void fdvr_set_log(void (*log)(const char *msg, void *ud), void *ud);
void fdvr_set_enabled(bool on);
bool fdvr_enabled(void);
void fdvr_set_grid(const char *grid);	// sent as it is written, JO22ma (dv_locator_text)
void fdvr_set_host(const char *host);	// "host" or "host:port", "" qso.freedv.org

//
// Each pass: the frequency of the receiver FreeDV listens on (0: no rig connected or not
// known yet, the station is not listed) and "USB", "LSB"
// or "" for its mode; FreeDV's own state is read here
//

void fdvr_update(uint64_t hz, const char *sideband);
void fdvr_get(struct fdvr_status *s);

// At exit: disconnects and stops the thread
void fdvr_shutdown(void);
