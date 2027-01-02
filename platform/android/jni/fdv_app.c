// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Android app as the host of FreeDV RADE, FreeDV Reporter and C4FM receive. See fdv_app.h.
//

#include "platform/android/jni/fdv_app.h"

#include <stddef.h>
#include <string.h>

#include <android/log.h>

#include "core/c4fm.h"
#include "core/c4fm_tx.h"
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
static bool G_C4FM_MUTED[2];	/* and while C4FM is decoded from it (2027-01-02) */
static int G_LATENCY_MS;	/* the rig's TX audio buffer */

static void mute_apply(int rx)
{
	if (G_S != NULL)
		session_set_rx_volume(G_S, rx, G_MUTED[rx] || G_C4FM_MUTED[rx] ? 0 : 255);
}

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
	mute_apply(rx);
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

//
// C4FM receive (core addition 96, 2027-01-02)
//

static void c4fm_rx_mute(int rx, bool on, void *ud)
{
	(void)ud;
	if (rx < 0 || rx > 1)
		return;
	G_C4FM_MUTED[rx] = on;
	mute_apply(rx);
}

static void c4fm_hook(bool on, void *ud)
{
	(void)ud;
	audio_aa_set_c4fm(on);
}

//
// C4FM transmit (core addition 98, 2027-01-02)
//

static int c4fm_tx_ptt(bool on)
{
	return G_S != NULL ? tx_ptt(G_S, on ? 1 : 0) : -1;
}

static int c4fm_tx_source(const struct tx_audio_source *src)
{
	if (G_S == NULL)
		return -1;
	tx_set_source(G_S, src);
	return 0;
}

// MAIN's place in rx[], as struct radio_state has it: by itself, or behind the selected one
static int main_slot(const struct radio_state *st)
{
	return st->receivers >= 2 && !st->rx_absolute && st->rx_selected.valid && st->rx_selected.value == 1 ? 1 : 0;
}

static void c4fm_tx_step(const struct session_info *in, const struct radio_state *st)
{
	const struct c4fm_tx_in ti = {
		.up = in->state == SESSION_CONNECTED,
		.audio = in->tx_available,
		.ptt = in->ptt,
		.st = st,
		.def = session_rig_def(G_S),
		.slot = main_slot(st),
		.notice = in->tx_notice,
		.latency_ms = G_LATENCY_MS,
		.now_ms = clock_mono_ms(),
	};
	struct c4fm_tx_status ts;

	c4fm_tx_pass(&ti);
	c4fm_tx_get(&ts);
	if (ts.on_air)
		tx_ptt_heartbeat(G_S);	/* the test, and the end of an over after the button is released */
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
	const struct c4fm_host ch = { .rx_mute = c4fm_rx_mute, .audio_hook = c4fm_hook, .log = host_log };
	const struct c4fm_tx_host th = { c4fm_tx_ptt, c4fm_tx_source, rig_set_mode_now, rig_log };

	fdv_init(&h);
	fdv_rig_init(&rh);
	c4fm_init(&ch);
	c4fm_tx_init(&th);
	fdvr_set_software("libx6100_app " APP_VERSION);
	fdvr_set_log(host_log, NULL);
}

// A new session (a connect, a reconnect) gets the receiver's mute again; NULL before a
// disconnect: RADE and C4FM off first, so no PTT or audio stays with the old one
void fdv_app_set_session(struct session *s)
{
	if (s == NULL) {
		fdv_stop();
		c4fm_stop();
		c4fm_tx_end();	/* unkeyed, MAIN's mode back with the disconnect */
		c4fm_tx_arm(false);	/* the next connect says: Remember */
		fdv_rig_end();	/* the rig back as it was, with the disconnect */
	}
	G_S = s;
	G_PTT = false;
	for (int rx = 0; rx < 2 && s != NULL; rx++)
		if (G_MUTED[rx] || G_C4FM_MUTED[rx])
			mute_apply(rx);
}

// The receivers' audio of this pass, each to who listens to it: the tap has one reader, RADE
// and C4FM may run together (2027-01-02). Read to its end also where nobody listens, so the
// next to listen starts from what comes next. No local AF in the app: the speech at full level
static void tap_pass(const struct fdv_status *fs, const struct c4fm_status *cs)
{
	const uint32_t rate = session_rx_tap_rate(G_S);

	for (int rx = 0; rx < 2; rx++) {
		float buf[C_TAP];
		size_t n;

		for (int guard = 0; guard < 64 && (n = session_rx_tap(G_S, rx, buf, C_TAP)) > 0; guard++) {
			if (fs->running && fs->rx == rx)
				fdv_feed(buf, n, rate, 255);
			if (cs->running && cs->rx == rx)
				c4fm_feed(buf, n, rate, 255);
		}
	}
	if (cs->running)
		c4fm_feed(NULL, 0, rate, 255);	/* the audio gone: seen, every pass */
}

void fdv_app_pass(void)
{
	struct fdv_status fs;
	struct c4fm_status cs;
	struct radio_state st;
	struct session_info in;
	struct fdv_rig_in ri;
	uint64_t hz = 0;
	const char *sb = "";

	fdv_get(&fs);
	c4fm_get(&cs);
	if (G_S == NULL) {
		fdvr_update(0, "");
		return;
	}
	session_get_state(G_S, &st);
	session_get_info(G_S, &in);
	ri = (struct fdv_rig_in){ in.state == SESSION_CONNECTED, &st, session_rig_def(G_S), { 0, 1 }, &fs, clock_mono_ms() };
	fdv_rig_pass(&ri);
	c4fm_set_codec(in.rx_codec);
	tap_pass(&fs, &cs);
	c4fm_tx_step(&in, &st);
	if (fs.running) {
		const uint32_t rate = session_rx_tap_rate(G_S);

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
	}
	fdvr_update(hz, sb);
}

// The session in use is about to go, another takes its place (a reconnect): what is on the air
// ends on the old one; TX C4FM stays on
void fdv_app_replace_session(void)
{
	c4fm_tx_end();
}

void fdv_app_set_latency(int ms)
{
	G_LATENCY_MS = ms;
	fdv_set_tx_latency(ms);
}

// No screen or no focus: a test signal nobody can stop ends
void fdv_app_screen_gone(void)
{
	struct c4fm_tx_status ts;

	c4fm_tx_get(&ts);
	if (ts.test)
		c4fm_tx_test();
}

// Passes at a speaking pace are wanted without a screen too
bool fdv_app_busy(void)
{
	struct c4fm_status cs;
	struct c4fm_tx_status ts;

	c4fm_get(&cs);
	c4fm_tx_get(&ts);
	return cs.running || ts.busy;
}

// The UI's PTT (render thread): with TX RADE or TX C4FM on the over goes as that (its end
// before unkeying), else the voice PTT as always. While C4FM still goes out after TX C4FM was
// turned off, and during TEST TX (which a press ends), there is no voice PTT
int fdv_app_ptt(void *ctx, int on)
{
	struct c4fm_tx_status ts;

	c4fm_tx_get(&ts);
	if (ts.test && on) {
		c4fm_tx_test();
		return -1;
	}
	if (fdv_tx_armed() && !ts.busy)
		return fdv_tx_key(on != 0);
	if (ts.armed || ts.busy)
		return c4fm_tx_key(on != 0);
	return tx_ptt(ctx, on);
}
