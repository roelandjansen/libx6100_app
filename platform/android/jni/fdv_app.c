// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Android app as the host of FreeDV RADE and FreeDV Reporter. See fdv_app.h.
//

#include "platform/android/jni/fdv_app.h"

#include <stddef.h>
#include <string.h>

#include <android/log.h>

#include "core/fdv.h"
#include "core/fdv_reporter.h"
#include "core/fdv_rig.h"
#include "core/session.h"
#include "core/udp_socket.h"
#include "platform/android/jni/audio_aaudio.h"

#define C_TAG		"libx6100_app"
#define C_TAP		4096	/* RX tap samples read at a time */

#ifndef APP_VERSION
#define APP_VERSION	"unknown"
#endif

// Render thread only, except where said
static struct session *G_S;
static bool G_PTT;		/* as last commanded through the host */
static bool G_MUTED[2];		/* the receiver's own audio off while RADE listens to it */

static int host_ptt(bool on, void *ud)
{
	(void)ud;
	if (G_S == NULL)
		return -1;
	if (tx_ptt(G_S, on ? 1 : 0) != 0)
		return -1;
	G_PTT = on;
	return 0;
}

static bool host_ptt_state(void *ud)
{
	(void)ud;
	return G_S != NULL && G_PTT;
}

static void host_rx_mute(int rx, bool on, void *ud)
{
	(void)ud;
	if (rx < 0 || rx > 1)
		return;
	G_MUTED[rx] = on;
	if (G_S != NULL)
		session_set_rx_volume(G_S, rx, on ? 0 : 255);
}

// USB-D, FIL2 and the roofing filter for RADE V2 (core addition 95)
static int rig_set_mode_now(int slot, int num, int data, int filter, bool at_end)
{
	if (G_S == NULL)
		return -1;
	return at_end ? session_at_end_mode(G_S, (uint8_t)slot, num, data, filter) :
		session_set_mode(G_S, (uint8_t)slot, num, data, filter);
}

static int rig_set_value_now(int slot, const char *type, int value, bool at_end)
{
	if (G_S == NULL)
		return -1;
	return at_end ? session_at_end_value(G_S, type, (uint8_t)slot, value) :
		session_set_value(G_S, type, (uint8_t)slot, value);
}

static void host_audio_hooks(bool on, void *ud)
{
	(void)ud;
	audio_aa_set_fdv(on);
}

static void host_log(const char *msg, void *ud)
{
	(void)ud;
	__android_log_print(ANDROID_LOG_INFO, C_TAG, "%s", msg);
}

static void rig_log(const char *msg)
{
	host_log(msg, NULL);
}

void fdv_app_init(void)
{
	const struct fdv_host h = {
		.ptt = host_ptt,
		.ptt_state = host_ptt_state,
		.rx_mute = host_rx_mute,
		.audio_hooks = host_audio_hooks,
		.log = host_log,
	};
	const struct fdv_rig_host rh = { rig_set_mode_now, rig_set_value_now, rig_log };

	fdv_init(&h);
	fdv_rig_init(&rh);
	fdvr_set_software("libx6100_app " APP_VERSION);
	fdvr_set_log(host_log, NULL);
}

// A new session (a connect, a reconnect) gets the receiver's mute again; NULL before a
// disconnect: RADE off first, so no PTT or audio stays with the old one
void fdv_app_set_session(struct session *s)
{
	if (s == NULL) {
		fdv_stop();
		fdv_rig_end();	/* the rig back as it was, with the disconnect */
	}
	G_S = s;
	G_PTT = false;
	for (int rx = 0; rx < 2 && s != NULL; rx++)
		if (G_MUTED[rx])
			session_set_rx_volume(s, rx, 0);
}

void fdv_app_pass(void)
{
	struct fdv_status fs;
	struct radio_state st;
	struct session_info in;
	struct fdv_rig_in ri;
	uint64_t hz = 0;
	const char *sb = "";

	fdv_get(&fs);
	if (G_S == NULL) {
		fdvr_update(0, "");
		return;
	}
	session_get_state(G_S, &st);
	session_get_info(G_S, &in);
	ri = (struct fdv_rig_in){ in.state == SESSION_CONNECTED, &st, session_rig_def(G_S), { 0, 1 }, &fs, clock_mono_ms() };
	fdv_rig_pass(&ri);
	if (fs.running) {
		float buf[C_TAP];
		const uint32_t rate = session_rx_tap_rate(G_S);
		size_t n;
		int guard = 0;

		// All that is there this pass; no local AF in the app: the speech at full level
		while ((n = session_rx_tap(G_S, fs.rx, buf, C_TAP)) > 0 && guard++ < 64)
			fdv_feed(buf, n, rate, 255);
		fdv_feed(NULL, 0, rate, 255);	/* the transmit state looked at, every pass */
		if (fs.tx)
			tx_ptt_heartbeat(G_S);	/* the end of over still going after the button is released */
		if (in.state == SESSION_CONNECTED && fs.rx >= 0 && fs.rx < RADIO_MAX_RX && st.rx[fs.rx].freq_valid[0]) {
			hz = st.rx[fs.rx].freq_hz[0];
			if (st.rx[fs.rx].mode[0].valid && strncmp(st.rx[fs.rx].mode[0].name, "USB", 3) == 0)
				sb = "USB";
			else if (st.rx[fs.rx].mode[0].valid && strncmp(st.rx[fs.rx].mode[0].name, "LSB", 3) == 0)
				sb = "LSB";
		}
	} else {
		float sink[C_TAP];
		int guard = 0;

		// Not listening: the tap emptied, so RADE starts from what comes next
		for (int rx = 0; rx < 2; rx++)
			while (session_rx_tap(G_S, rx, sink, C_TAP) > 0 && guard++ < 64)
				;
	}
	fdvr_update(hz, sb);
}

// The UI's PTT (render thread): with TX RADE on the over goes as RADE (the end of over
// before unkeying), else the voice PTT as always
int fdv_app_ptt(void *ctx, int on)
{
	if (fdv_tx_armed())
		return fdv_tx_key(on != 0);
	return tx_ptt(ctx, on);
}
