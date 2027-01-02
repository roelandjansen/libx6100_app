// SPDX-License-Identifier: GPL-3.0-or-later
//
// Android app core: render thread with LVGL, input, audio and session
//

#include "platform/android/jni/app.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <android/log.h>
#include <android/looper.h>
#include <android/native_activity.h>

#include "lvgl.h"

#include "platform/android/jni/audio_aaudio.h"
#include "platform/android/jni/fdv_app.h"
#include "core/c4fm.h"
#include "core/fdv.h"
#include "core/fdv_reporter.h"
#include "ui/ui.h"

#define C_TAG		"libx6100_app"
#define C_FRAME_MS	33
#define C_HEARTBEAT_MS	1000
#define C_LOOPER_INPUT	1

//
// Fonts tried in order (system fonts of current Android versions)
//
static const char *const C_FONTS[] = {
	"/system/fonts/Roboto-Regular.ttf",
	"/system/fonts/RobotoStatic-Regular.ttf",
	"/system/fonts/DroidSans.ttf",
	NULL
};

// Monospace fonts tried in order (2026-12-08): every character as wide as the next, so
// values do not move as they change; none: the proportional one above
static const char *const C_MONO_FONTS[] = {
	"/system/fonts/DroidSansMono.ttf",
	"/system/fonts/CutiveMono.ttf",
	NULL
};

static struct {

	//
	// Set before start
	//
	struct profile prof;
	bool mic_allowed;

	//
	// Reconnect after a lost link (watch_link)
	//
	uint32_t t_lost;
	bool reconnecting;
	bool had_tx;		/* this connection had TX: a reconnect that gets none (the old session still
				   held it at wfserver, 2026-11-20) connects again, C_TX_RETRY_N times */
	uint32_t t_txretry;
	int n_txretry;

	//
	// Main thread -> render thread handover (lock)
	//
	pthread_mutex_t lock;
	pthread_cond_t ack;
	ANativeWindow *new_win;
	bool win_changed;
	AInputQueue *new_queue;
	bool queue_changed;
	int32_t inset_top;
	int32_t inset_bottom;
	bool insets_changed;
	bool pause;
	bool quit;
	bool exited;

	// Power off (2026-12-12): the LAN connection is left as well, the activity finished
	// (disconnect, back to the profiles) once the standby command has gone out
	ANativeActivity *activity;
	uint32_t finish_at;	/* tick_ms() to finish, 0 none */
	atomic_uint rx_gain;	/* the RX gain in use, %: moved live in the Volume popup, read by Java on pause (2026-12-12) */

	pthread_t thread;
	bool running;
	_Atomic(ALooper *) looper;

	//
	// Render thread only
	//
	ANativeWindow *win;
	AInputQueue *queue;
	struct session *s;
	struct ui_ops ops;
	struct ui_font_data font;
	lv_display_t *disp;
	lv_indev_t *indev;
	uint16_t *shadow;
	void *draw_buf;
	int32_t w;
	int32_t h;
	int32_t ui_top;
	int32_t ui_bottom;
	bool ui_up;
	int32_t touch_x;
	int32_t touch_y;
	bool touch_down;
} G = {
	.lock = PTHREAD_MUTEX_INITIALIZER,
	.ack = PTHREAD_COND_INITIALIZER,
};

static uint32_t tick_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

//
// Power off (2026-12-12): after the rig is sent to standby the LAN connection goes too, as
// when leaving: the activity is finished 1.5 s later (the 18 00 out and answered), which
// disconnects and goes back to the profiles. Power on as before
//

#define C_POWER_OFF_LEAVE_MS	1500u

void app_set_activity(ANativeActivity *a)
{
	G.activity = a;
}

static int app_power(void *ctx, int on)
{
	const int rc = session_power(ctx, on);

	if (rc == 0 && on == 0)
		G.finish_at = tick_ms() + C_POWER_OFF_LEAVE_MS;
	return rc;
}

// RX gain moved live (2026-12-12): kept in the profile, so a reconnect keeps it, and for
// Java, which saves it into the connection when the activity pauses
static void app_set_rx_gain(void *ctx, unsigned int pct)
{
	session_set_rx_gain(ctx, pct);
	G.prof.rx_gain = pct;
	atomic_store(&G.rx_gain, pct);
}

unsigned int app_get_rx_gain(void)
{
	return atomic_load(&G.rx_gain);
}

// The UI's ops for the session, power off leaving as above
static void ops_for(struct session *s)
{
	ui_ops_from_session(&G.ops, s);
	G.ops.power = app_power;
	G.ops.set_rx_gain = app_set_rx_gain;
	G.ops.ptt = fdv_app_ptt;	/* RADE while TX RADE is on (core addition 91) */
}

static void wake(void)
{
	ALooper *l = atomic_load(&G.looper);

	if (l != NULL)
		ALooper_wake(l);
}

// bt_mic: the Java side put a Bluetooth headset in call mode; the streams follow it
void app_set_profile(const struct profile *p, bool mic_allowed, bool bt_mic)
{
	char rig[80];

	G.prof = *p;
	atomic_store(&G.rx_gain, p->rx_gain);
	G.mic_allowed = mic_allowed;
	audio_aa_set_voice(bt_mic);
	snprintf(rig, sizeof(rig), "%.70s:%u", p->host, (unsigned int)p->port_control);
	ui_set_fdv_rig(rig);	/* FreeDV's settings are per rig */
}

// The app's own data directory (NativeActivity internalDataPath): the UI keeps its steps
// there (2026-11-22). Before app_start, from onCreate
void app_set_data_dir(const char *dir)
{
	char path[256];

	if (dir == NULL || dir[0] == '\0')
		return;
	snprintf(path, sizeof(path), "%s/ui_state", dir);
	ui_set_state_path(path);
	snprintf(path, sizeof(path), "%s/rec", dir);	/* RadioActivity makes it and watches it */
	ui_set_rec_dir(path);
}

void app_set_insets(int32_t top, int32_t bottom)
{
	pthread_mutex_lock(&G.lock);
	if (top != G.inset_top || bottom != G.inset_bottom) {
		G.inset_top = top;
		G.inset_bottom = bottom;
		G.insets_changed = true;
	}
	pthread_mutex_unlock(&G.lock);
	wake();
}

//
// Display: LVGL renders into partial buffers, the flush callback copies
// into a full-frame shadow, the last flush of a frame posts it
//

static void present(void)
{
	ANativeWindow_Buffer buf;
	int32_t y;

	if (G.win == NULL || G.shadow == NULL)
		return;
	if (ANativeWindow_lock(G.win, &buf, NULL) != 0)
		return;
	if (buf.width == G.w && buf.height == G.h && buf.format == WINDOW_FORMAT_RGB_565) {
		for (y = 0; y < G.h; y++)
			memcpy((uint16_t *)buf.bits + (size_t)y * (size_t)buf.stride,
					G.shadow + (size_t)y * (size_t)G.w, (size_t)G.w * 2u);
	}
	ANativeWindow_unlockAndPost(G.win);
}

static void flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
	const int32_t w = lv_area_get_width(a);
	int32_t y;

	for (y = a->y1; y <= a->y2; y++)
		memcpy(G.shadow + (size_t)y * (size_t)G.w + (size_t)a->x1,
				px + (size_t)(y - a->y1) * (size_t)w * 2u, (size_t)w * 2u);
	if (lv_display_flush_is_last(d))
		present();
	lv_display_flush_ready(d);
}

static void touch_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
	(void)indev;
	data->point.x = G.touch_x;
	data->point.y = G.touch_y;
	data->state = G.touch_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void *read_file(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	void *buf = NULL;
	long n;

	if (f == NULL)
		return NULL;
	if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0) {
		buf = malloc((size_t)n);
		if (buf != NULL && fread(buf, 1, (size_t)n, f) != (size_t)n) {
			free(buf);
			buf = NULL;
		}
		*len = (size_t)n;
	}
	fclose(f);
	return buf;
}

static void ui_down(void)
{
	if (G.ui_up) {
		ui_release_ptt();
		ui_destroy();
		G.ui_up = false;
	}
	if (G.indev != NULL)
		lv_indev_delete(G.indev);
	G.indev = NULL;
	if (G.disp != NULL)
		lv_display_delete(G.disp);
	G.disp = NULL;
	free(G.shadow);
	free(G.draw_buf);
	G.shadow = NULL;
	G.draw_buf = NULL;
}

//
// Build display and UI for the window size (first window, size or inset change)
//

static void ui_up(int32_t top, int32_t bottom)
{
	const int32_t w = ANativeWindow_getWidth(G.win);
	const int32_t h = ANativeWindow_getHeight(G.win);
	const size_t part = (size_t)w * (size_t)(h / 8) * 2u;

	if (G.s == NULL)
		return;
	if (G.ui_up && w == G.w && h == G.h && top == G.ui_top && bottom == G.ui_bottom) {
		lv_obj_invalidate(lv_screen_active());
		return;
	}
	ui_down();

	G.w = w;
	G.h = h;
	G.ui_top = top;
	G.ui_bottom = bottom;
	G.shadow = calloc((size_t)w * (size_t)h, 2u);
	G.draw_buf = malloc(part);
	if (G.shadow == NULL || G.draw_buf == NULL)
		return;

	G.disp = lv_display_create(w, h);
	lv_display_set_color_format(G.disp, LV_COLOR_FORMAT_RGB565);
	lv_display_set_buffers(G.disp, G.draw_buf, NULL, (uint32_t)part, LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(G.disp, flush_cb);
	G.indev = lv_indev_create();
	lv_indev_set_type(G.indev, LV_INDEV_TYPE_POINTER);
	lv_indev_set_read_cb(G.indev, touch_cb);
	lv_indev_set_display(G.indev, G.disp);

	if (ui_create(G.disp, &G.ops, &G.font, top, bottom) == 0) {
		ui_set_rx_gain(G.prof.rx_gain);
		G.ui_up = true;
	} else {
		__android_log_print(ANDROID_LOG_ERROR, C_TAG, "ui_create failed");
	}
}

//
// Input: pointer 0 drives the LVGL pointer; keys go back to the system
// (back finishes the activity, volume keys set the media volume)
//

static void handle_input(void)
{
	AInputEvent *ev = NULL;

	while (G.queue != NULL && AInputQueue_getEvent(G.queue, &ev) >= 0) {
		int handled = 0;

		if (AInputQueue_preDispatchEvent(G.queue, ev) != 0)
			continue;

		if (AInputEvent_getType(ev) == AINPUT_EVENT_TYPE_MOTION) {
			const int32_t act = AMotionEvent_getAction(ev) & AMOTION_EVENT_ACTION_MASK;

			G.touch_x = (int32_t)AMotionEvent_getX(ev, 0);
			G.touch_y = (int32_t)AMotionEvent_getY(ev, 0);
			if (act == AMOTION_EVENT_ACTION_DOWN || act == AMOTION_EVENT_ACTION_MOVE)
				G.touch_down = true;
			else if (act == AMOTION_EVENT_ACTION_UP || act == AMOTION_EVENT_ACTION_CANCEL)
				G.touch_down = false;
			handled = 1;
		}
		AInputQueue_finishEvent(G.queue, ev, handled);
	}
}

static int on_looper_input(int fd, int events, void *data)
{
	(void)fd;
	(void)events;
	(void)data;
	handle_input();
	return 1;
}

static void on_notify(void *ctx)
{
	(void)ctx;
	wake();
}

//
// Pick up main-thread handovers
//

static bool take_changes(void)
{
	bool quit;
	bool win_changed;
	bool queue_changed;
	bool insets_changed;
	bool pause;
	ANativeWindow *win;
	AInputQueue *q;
	int32_t top;
	int32_t bottom;

	pthread_mutex_lock(&G.lock);
	quit = G.quit;
	win_changed = G.win_changed;
	queue_changed = G.queue_changed;
	insets_changed = G.insets_changed;
	pause = G.pause;
	win = G.new_win;
	q = G.new_queue;
	top = G.inset_top;
	bottom = G.inset_bottom;
	G.pause = false;
	G.insets_changed = false;
	pthread_mutex_unlock(&G.lock);

	if (pause && G.ui_up) {
		ui_release_ptt();
		fdv_app_screen_gone();
	}

	if (queue_changed) {
		if (G.queue != NULL)
			AInputQueue_detachLooper(G.queue);
		G.queue = q;
		G.touch_down = false;
		if (G.queue != NULL)
			AInputQueue_attachLooper(G.queue, atomic_load(&G.looper), C_LOOPER_INPUT, on_looper_input, NULL);
	}

	if (win_changed) {
		if (G.win != NULL) {
			// The window goes away: no heartbeat without a screen, release PTT now
			if (G.ui_up)
				ui_release_ptt();
			fdv_app_screen_gone();
			ANativeWindow_release(G.win);
		}
		G.win = win;
		if (G.win != NULL) {
			ANativeWindow_acquire(G.win);
			ANativeWindow_setBuffersGeometry(G.win, 0, 0, WINDOW_FORMAT_RGB_565);
			ui_up(top, bottom);
		}
	} else if (insets_changed && G.win != NULL) {
		ui_up(top, bottom);
	}

	if (queue_changed || win_changed) {
		pthread_mutex_lock(&G.lock);
		G.queue_changed = false;
		G.win_changed = false;
		pthread_cond_broadcast(&G.ack);
		pthread_mutex_unlock(&G.lock);
	}

	return quit;
}

static void start_session(void)
{
	const struct session_hooks hooks = { on_notify, NULL, NULL, NULL, NULL, NULL };

	G.prof.dev_rate = 0;
	G.prof.cap_rate = 0;
	if (audio_aa_open_playback() == 0)
		G.prof.dev_rate = AUDIO_AA_RATE;
	if (G.mic_allowed && audio_aa_open_capture() == 0)
		G.prof.cap_rate = AUDIO_AA_RATE;
	G.prof.ptt_heartbeat_ms = C_HEARTBEAT_MS;

	if (session_connect(&G.s, &G.prof, &hooks) != 0) {
		__android_log_print(ANDROID_LOG_ERROR, C_TAG, "session_connect failed");
		audio_aa_close();
		G.s = NULL;
		return;
	}
	audio_aa_attach(G.s);
	fdv_app_set_session(G.s);
	fdv_app_set_latency((int)G.prof.tx_latency);
	ops_for(G.s);
}

//
// A lost link (or the radio gone): connect again after C_RECONNECT_MS (2026-11-18), as a
// new connect by hand did. The audio callbacks leave the old session first, the screen
// keeps going on the new one (ui_set_ctx); a connect that fails is tried again
//

#define C_RECONNECT_MS	2000u

static void reconnect_session(void)
{
	const struct session_hooks hooks = { on_notify, NULL, NULL, NULL, NULL, NULL };
	struct session *ns = NULL;

	// The new one first: a failed connect keeps the old (lost) one, tried again later
	if (session_connect(&ns, &G.prof, &hooks) != 0) {
		__android_log_print(ANDROID_LOG_ERROR, C_TAG, "reconnect: session_connect failed");
		return;
	}
	if (G.ui_up)
		ui_release_ptt();
	fdv_app_replace_session();
	audio_aa_detach();
	if (G.s != NULL)
		session_disconnect(G.s);
	G.s = ns;
	audio_aa_attach(G.s);
	fdv_app_set_session(G.s);	/* RADE goes on with the new session */
	ops_for(G.s);
	if (G.ui_up)
		ui_set_ctx(G.s);
}

//
// TX back after a reconnect (2026-11-20): wfserver gives TX audio to the first client
// only. A reconnect connects the new session before it closes the old one, so a server
// that still holds the old one refuses TX to the new one (TX IN USE). When this
// connection had TX, connect once more C_TX_RETRY_MS later, by then the old session is
// gone; at most C_TX_RETRY_N times (another client, wfview, may hold it for good)
//

#define C_TX_RETRY_MS	3000u
#define C_TX_RETRY_N	3

static void watch_tx(const struct session_info *in, uint32_t t)
{
	if (G.s == NULL || in->state != SESSION_CONNECTED)
		return;

	if (in->tx_available) {
		G.had_tx = true;
		G.n_txretry = 0;
		G.t_txretry = 0;
		return;
	}
	if (!G.had_tx || !in->tx_refused || G.n_txretry >= C_TX_RETRY_N)
		return;

	if (G.t_txretry == 0) {
		G.t_txretry = t != 0 ? t : 1;
		return;
	}
	if (t - G.t_txretry >= C_TX_RETRY_MS) {
		G.n_txretry++;
		G.t_txretry = 0;
		__android_log_print(ANDROID_LOG_WARN, C_TAG, "TX refused after a reconnect: connecting again (%d/%d)",
				G.n_txretry, C_TX_RETRY_N);
		reconnect_session();
	}
}

static void watch_link(void)
{
	const uint32_t t = tick_ms();
	struct session_info in;
	bool lost;

	if (G.s == NULL) {
		lost = G.reconnecting;	/* a reconnect that failed: again */
	} else {
		session_get_info(G.s, &in);
		lost = in.state == SESSION_LOST || in.state == SESSION_RADIO_GONE;
	}

	if (!lost) {
		G.t_lost = 0;
		G.reconnecting = false;
		watch_tx(&in, t);
		return;
	}
	if (G.t_lost == 0) {
		G.t_lost = t != 0 ? t : 1;
		// Why, for adb logcat (2026-11-19: "no audio" now and then)
		if (G.s != NULL)
			__android_log_print(ANDROID_LOG_WARN, C_TAG,
					"link lost: %s; audio packets %u, dropped late %u, lateness %d ms, "
					"underruns %u, overrun frames %u; reconnect in %d ms",
					in.status, (unsigned)in.audio_packets, (unsigned)in.audio_dropped_late,
					in.audio_lateness_ms, (unsigned)in.audio_underruns,
					(unsigned)in.audio_overrun_frames, C_RECONNECT_MS);
		return;
	}
	if (t - G.t_lost >= C_RECONNECT_MS) {
		G.reconnecting = true;
		G.t_lost = 0;
		reconnect_session();
	}
}

static void *render_thread(void *arg)
{
	ALooper *looper = ALooper_prepare(0);
	size_t i;

	(void)arg;
	atomic_store(&G.looper, looper);

	for (i = 0; C_FONTS[i] != NULL && G.font.ttf == NULL; i++)
		G.font.ttf = read_file(C_FONTS[i], &G.font.len);
	if (G.font.ttf == NULL)
		__android_log_print(ANDROID_LOG_ERROR, C_TAG, "no system font found");
	for (i = 0; C_MONO_FONTS[i] != NULL && G.font.mono == NULL; i++)
		G.font.mono = read_file(C_MONO_FONTS[i], &G.font.mono_len);
	if (G.font.mono == NULL)
		__android_log_print(ANDROID_LOG_INFO, C_TAG, "no monospace system font, the proportional one");

	lv_init();
	lv_tick_set_cb(tick_ms);
	fdv_app_init();	/* FreeDV RADE and Reporter, C4FM receive, with the app as host (2026-12-24) */
	start_session();

	for (;;) {
		uint32_t next = C_FRAME_MS;

		if (take_changes())
			break;

		audio_aa_service();
		watch_link();
		if (G.finish_at != 0 && (int32_t)(tick_ms() - G.finish_at) >= 0) {
			G.finish_at = 0;	/* powered off: leave, as back (2026-12-12) */
			if (G.activity != NULL)
				ANativeActivity_finish(G.activity);
		}
		fdv_app_pass();	/* FreeDV and C4FM: the RX tap to them, the reporter */
		if (G.s != NULL && !audio_aa_capture_ok())
			tx_capture_lost(G.s);

		if (G.s != NULL && G.ui_up && G.win != NULL) {
			ui_poll();
			next = lv_timer_handler();
			if (next > C_FRAME_MS)
				next = C_FRAME_MS;
		} else if (G.win == NULL) {
			// No screen: nothing to draw, look again for handovers now and then
			// (C4FM: a speech frame each 100 ms, its audio taken more often; the end of an over
			// of ours, 2027-01-02)
			next = fdv_app_busy() ? 50 : 250;
		}

		ALooper_pollOnce((int)next, NULL, NULL, NULL);
	}

	// Shutdown: RADE and the reporter off, PTT off, audio callbacks stopped, then the session
	if (G.ui_up)
		ui_release_ptt();
	fdv_app_set_session(NULL);
	fdvr_shutdown();
	c4fm_shutdown();
	fdv_shutdown();
	audio_aa_close();
	if (G.s != NULL)
		session_disconnect(G.s);
	G.s = NULL;
	ui_down();
	if (G.queue != NULL)
		AInputQueue_detachLooper(G.queue);
	G.queue = NULL;
	if (G.win != NULL)
		ANativeWindow_release(G.win);
	G.win = NULL;
	lv_deinit();
	free((void *)(uintptr_t)G.font.ttf);
	G.font.ttf = NULL;
	free((void *)(uintptr_t)G.font.mono);
	G.font.mono = NULL;
	atomic_store(&G.looper, NULL);

	pthread_mutex_lock(&G.lock);
	G.exited = true;
	pthread_cond_broadcast(&G.ack);
	pthread_mutex_unlock(&G.lock);
	return NULL;
}

int app_start(void)
{
	if (G.running)
		return 0;

	pthread_mutex_lock(&G.lock);
	G.quit = false;
	G.exited = false;
	G.new_win = NULL;
	G.new_queue = NULL;
	G.win_changed = false;
	G.queue_changed = false;
	pthread_mutex_unlock(&G.lock);

	if (pthread_create(&G.thread, NULL, render_thread, NULL) != 0)
		return -1;
	G.running = true;
	return 0;
}

//
// Hand an object over and wait until the render thread took it (and let go
// of the previous one)
//

static void handover_wait(bool *flag)
{
	struct timespec ts;

	while (*flag && G.running && !G.exited) {
		wake();
		clock_gettime(CLOCK_REALTIME, &ts);
		ts.tv_nsec += 100000000L;
		if (ts.tv_nsec >= 1000000000L) {
			ts.tv_sec++;
			ts.tv_nsec -= 1000000000L;
		}
		pthread_cond_timedwait(&G.ack, &G.lock, &ts);
	}
}

void app_set_window(ANativeWindow *win)
{
	pthread_mutex_lock(&G.lock);
	G.new_win = win;
	G.win_changed = true;
	handover_wait(&G.win_changed);
	pthread_mutex_unlock(&G.lock);
}

void app_set_input(AInputQueue *q)
{
	pthread_mutex_lock(&G.lock);
	G.new_queue = q;
	G.queue_changed = true;
	handover_wait(&G.queue_changed);
	pthread_mutex_unlock(&G.lock);
}

void app_pause(void)
{
	pthread_mutex_lock(&G.lock);
	G.pause = true;
	pthread_mutex_unlock(&G.lock);
	wake();
}

void app_stop(void)
{
	if (!G.running)
		return;

	pthread_mutex_lock(&G.lock);
	G.quit = true;
	pthread_mutex_unlock(&G.lock);
	wake();
	pthread_join(G.thread, NULL);
	G.running = false;
}
