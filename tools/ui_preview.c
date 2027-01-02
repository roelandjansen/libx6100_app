// SPDX-License-Identifier: GPL-3.0-or-later
//
// Host preview of the operating screen: renders the UI with made-up radio
// data into memory and writes it as a binary PPM.
//
//	ui-preview <font.ttf> <out.ppm> [width] [height] [mode|keypad|text|vol|tx|refuse1|refuse2|dv|dvrx|dvinfo|fdv|c4fm|c4set|c4heard|lines]
//	(UI_PREVIEW_MONO=<mono.ttf>: the monospace font the app uses on Android)
//

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "lvgl.h"

#include "core/c4fm.h"
#include "core/c4fm_tx.h"
#include "core/fdv.h"
#include "core/rigfile.h"
#include "ui/ui.h"
#include "ui/ui_chooser.h"

static struct {
	int32_t w;
	int32_t h;
	uint16_t *fb;
	struct radio_state st;
	struct rig_def rig;
	bool rig_ok;
	uint32_t seq;
	uint32_t step;
	bool tx;
	int refusing;		/* refuse1 / refuse2: the rig refusing commands (addition 59) */
	bool dv;		/* dv: an IC-9700 in DV, the D-STAR routes open (2026-12-10) */
} G;

static uint32_t tick_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
	const int32_t w = lv_area_get_width(a);
	int32_t y;

	for (y = a->y1; y <= a->y2; y++)
		memcpy(G.fb + (size_t)y * (size_t)G.w + (size_t)a->x1,
				px + (size_t)(y - a->y1) * (size_t)w * 2u, (size_t)w * 2u);
	lv_display_flush_ready(d);
}

//
// Made-up radio
//

static void op_get_state(void *ctx, struct radio_state *out)
{
	(void)ctx;
	*out = G.st;
}

static void op_get_info(void *ctx, struct session_info *out)
{
	(void)ctx;
	memset(out, 0, sizeof(*out));
	out->state = SESSION_CONNECTED;
	snprintf(out->radio_name, sizeof(out->radio_name), "%s", G.refusing != 0 ? "IC-9700" : "X6100");
	if (G.refusing != 0)
		out->civ_addr = 0xa2;
	out->audio_latency_ms = 150;
	out->tx_available = true;
	out->ptt = G.tx;
	out->ptt_remaining_s = G.tx ? 284 : 0;
}

static bool op_get_scope_row(void *ctx, struct radio_scope_row *out)
{
	static const double sig[][3] = {
		{ 7074400, 40, 1500 }, { 7076200, 70, 300 }, { 7078000, 55, 2400 },
		{ 7071500, 30, 900 }, { 7082300, 95, 2700 }, { 7086000, 25, 500 }
	};
	size_t i;
	size_t k;

	(void)ctx;
	memset(out, 0, sizeof(*out));
	out->valid = true;
	out->seq = ++G.seq;
	out->low_hz = 7065000;
	out->high_hz = 7089000;
	out->len = 475;
	for (i = 0; i < out->len; i++) {
		const double hz = 7065000.0 + 24000.0 * (double)i / (double)out->len;
		double v = 18.0 + (double)(rand() % 12);

		for (k = 0; k < sizeof(sig) / sizeof(sig[0]); k++) {
			const double d = (hz - sig[k][0]) / (sig[k][2] / 2.0);

			if (d > -1.0 && d < 1.0 && (G.seq / 7 + k) % 3 != 0)
				v += sig[k][1] * (1.0 - d * d) * (0.7 + (double)(rand() % 30) / 100.0);
		}
		out->bins[i] = (uint8_t)(v > 160 ? 160 : v);
	}
	return true;
}

static const struct rig_def *op_get_rig(void *ctx)
{
	(void)ctx;
	return G.rig_ok ? &G.rig : NULL;
}

static int op_i(void *ctx)
{
	(void)ctx;
	return 0;
}

static int op_set_freq(void *ctx, uint64_t hz)
{
	(void)ctx;
	G.st.rx[0].freq_hz[0] = hz;
	return 0;
}

static int op_tune(void *ctx, int steps)
{
	(void)ctx;
	G.st.rx[0].freq_hz[0] += (uint64_t)((int64_t)steps * G.step);
	return 0;
}

static int op_set_mode(void *ctx, int m, int d, int f)
{
	(void)ctx;
	(void)m;
	(void)d;
	(void)f;
	return 0;
}

static int op_set_value(void *ctx, const char *t, int v)
{
	(void)ctx;
	(void)t;
	(void)v;
	return 0;
}

static int op_power(void *ctx, int on)
{
	(void)ctx;
	(void)on;
	return 0;
}

static int op_get_value(void *ctx, const char *t)
{
	(void)ctx;
	(void)t;
	return 0;
}

static int op_set_span(void *ctx, uint32_t h)
{
	(void)ctx;
	(void)h;
	return 0;
}

static void op_set_step(void *ctx, uint32_t hz)
{
	(void)ctx;
	G.step = hz;
}

static uint32_t op_get_step(void *ctx)
{
	(void)ctx;
	return G.step;
}

static void op_set_lock(void *ctx, bool l)
{
	(void)ctx;
	(void)l;
}

static bool op_get_lock(void *ctx)
{
	(void)ctx;
	return false;
}

static void op_set_volume(void *ctx, uint8_t v)
{
	(void)ctx;
	(void)v;
}

static void op_set_rx_gain(void *ctx, unsigned int pct)
{
	(void)ctx;
	(void)pct;
}

static int op_set_dv_tx(void *ctx, const char *ur, const char *r1, const char *r2)
{
	(void)ctx;
	(void)ur;
	(void)r1;
	(void)r2;
	return 0;
}

static int op_ptt(void *ctx, int on)
{
	(void)ctx;
	(void)on;
	return 0;
}

static void fake_state(void)
{
	struct radio_rx *rx = &G.st.rx[0];

	memset(&G.st, 0, sizeof(G.st));
	G.st.rig_valid = true;
	snprintf(G.st.model, sizeof(G.st.model), "%s", G.refusing != 0 ? "IC-9700" : "X6100");
	if (G.refusing != 0)
		G.st.refusing = (struct radio_value){ true, G.refusing };
	G.st.amp_max = 160;
	rx->freq_valid[0] = true;
	rx->freq_hz[0] = 7077000;
	rx->mode[0].valid = true;
	rx->mode[0].num = 1;
	rx->mode[0].filter = 2;
	snprintf(rx->mode[0].name, sizeof(rx->mode[0].name), "%s", getenv("UI_PREVIEW_C4FM") != NULL ? "FM" : "USB");
	snprintf(rx->mode[0].filter_name, sizeof(rx->mode[0].filter_name), "FIL2");
	if (G.dv) {
		snprintf(G.st.model, sizeof(G.st.model), "IC-9700");
		snprintf(rx->mode[0].name, sizeof(rx->mode[0].name), "DV");
		rx->freq_hz[0] = 438412500;
		G.st.dv.my_valid = true;
		snprintf(G.st.dv.my, sizeof(G.st.dv.my), "PA0FAK  ");
		G.st.dv.tx_valid = true;
		snprintf(G.st.dv.ur, sizeof(G.st.dv.ur), "REF030CL");
		snprintf(G.st.dv.r1, sizeof(G.st.dv.r1), "PI1UTR B");
		snprintf(G.st.dv.r2, sizeof(G.st.dv.r2), "PI1UTR G");
		// dvrx: a station heard (core addition 69), the routes not open (2026-12-11)
		G.st.dv.rx_valid = true;
		G.st.dv.rx_seq = 1;
		G.st.dv.rx_seen = true;
		snprintf(G.st.dv.rx_call, sizeof(G.st.dv.rx_call), "PA3XYZ  ");
		snprintf(G.st.dv.rx_note, sizeof(G.st.dv.rx_note), "9700");
		snprintf(G.st.dv.rx_ur, sizeof(G.st.dv.rx_ur), "CQCQCQ  ");
		snprintf(G.st.dv.rx_r1, sizeof(G.st.dv.rx_r1), "PI1UTR B");
		snprintf(G.st.dv.rx_r2, sizeof(G.st.dv.rx_r2), "PI1UTR G");
		G.st.dv.rx_msg_valid = true;
		snprintf(G.st.dv.rx_msg, sizeof(G.st.dv.rx_msg), "Hello from Amsterdam");
		G.st.dv.rx_status.valid = true;
		G.st.dv.rx_status.value = 0x50;
		G.st.dv.gps_valid = true;	/* addition 70 */
		snprintf(G.st.dv.gps_call, sizeof(G.st.dv.gps_call), "PA3XYZ-7");
		snprintf(G.st.dv.gps_locator, sizeof(G.st.dv.gps_locator), "JO22NC");
		G.st.dv.gps_lat = 52.08538;
		G.st.dv.gps_lon = 5.12427;
		G.st.dv.my_pos_valid = true;	/* addition 71: the rig in Amsterdam */
		G.st.dv.my_lat = 52.3676;
		G.st.dv.my_lon = 4.9041;
	}
	rx->scope.mode.valid = true;
	rx->scope.mode.value = 0;
	rx->scope.span_hz.valid = true;
	rx->scope.span_hz.value = 12000;
	G.st.meter[RADIO_METER_S].valid = true;
	G.st.meter[RADIO_METER_S].cal = 10.0;
	G.st.meter[RADIO_METER_VD] = (struct radio_meter_value){ true, 92, 6.8, false };	/* a low 705 battery */
	G.st.meter[RADIO_METER_ID] = (struct radio_meter_value){ true, 40, 0.4, false };
	G.st.agc = (struct radio_value){ true, 2 };
	G.st.preamp = (struct radio_value){ true, 1 };
	G.st.attenuator = (struct radio_value){ true, 0 };
	G.st.antenna = (struct radio_value){ true, 1 };	/* ANT2 IO-A where the rig has them */
	G.st.rx_antenna = (struct radio_value){ true, 1 };
	if (getenv("UI_PREVIEW_SQL") != NULL)	/* open / shut: the RX lamp (core addition 82) */
		G.st.rx[0].sql_open = (struct radio_value){ true, strcmp(getenv("UI_PREVIEW_SQL"), "open") == 0 };
	G.st.dual_watch = (struct radio_value){ true, 0 };	/* DW and SQL where the rig has them: a full AGC row */
	G.st.squelch = (struct radio_value){ true, 60 };
	G.st.rx[0].squelch = G.st.squelch;
	G.st.transmit = (struct radio_value){ true, G.tx ? 1 : 0 };
	G.st.split = (struct radio_value){ true, 0 };
	if (G.tx) {
		G.st.meter[RADIO_METER_POWER] = (struct radio_meter_value){ true, 180, 8.2, false };
		G.st.meter[RADIO_METER_SWR] = (struct radio_meter_value){ true, 40, 1.3, false };
		G.st.meter[RADIO_METER_ALC] = (struct radio_meter_value){ true, 20, 0.2, false };
	}
}

static int write_ppm(const char *path)
{
	FILE *f = fopen(path, "wb");
	size_t i;

	if (f == NULL)
		return -1;
	fprintf(f, "P6\n%d %d\n255\n", (int)G.w, (int)G.h);
	for (i = 0; i < (size_t)G.w * (size_t)G.h; i++) {
		const uint16_t c = G.fb[i];
		const unsigned char rgb[3] = {
			(unsigned char)(((c >> 11) & 0x1fu) * 255u / 31u),
			(unsigned char)(((c >> 5) & 0x3fu) * 255u / 63u),
			(unsigned char)((c & 0x1fu) * 255u / 31u)
		};

		fwrite(rgb, 1, 3, f);
	}
	return fclose(f);
}

static void *read_file(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	void *buf;
	long n;

	if (f == NULL)
		return NULL;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = malloc((size_t)n);
	if (buf != NULL && fread(buf, 1, (size_t)n, f) != (size_t)n) {
		free(buf);
		buf = NULL;
	}
	fclose(f);
	*len = (size_t)n;
	return buf;
}

// C4FM transmit as its menu and lines show it: a rig that takes everything

static bool G_TX_ON;

static int tx_host_ptt(bool on)
{
	G_TX_ON = on;
	return 0;
}

static int tx_host_source(const struct tx_audio_source *src)
{
	static float x[4800];

	if (src != NULL) {
		for (size_t i = 0; i < 4800; i++)
			x[i] = (float)((i * 37u) % 200u) / 2000.0f - 0.05f;
		src->fill(src->ud, x, 4800, 48000);
	}
	return 0;
}

static int tx_host_mode(int slot, int num, int data, int filter, bool at_end)
{
	(void)slot;
	(void)at_end;
	G.st.rx[0].mode[0].num = num;
	G.st.rx[0].mode[0].data = data;
	G.st.rx[0].mode[0].filter = filter;
	return 0;
}

static void c4fm_tx_show(const char *what, const char *call)
{
	const struct c4fm_tx_host h = { tx_host_ptt, tx_host_source, tx_host_mode, NULL };
	struct c4fm_tx_in in = { .up = true, .audio = true, .st = &G.st, .def = &G.rig, .latency_ms = 150, .now_ms = 1000 };

	c4fm_tx_init(&h);
	fdv_set_callsign(call);
	c4fm_tx_arm(true);
	if (strcmp(what, "test") == 0)
		c4fm_tx_test();
	else if (strcmp(what, "armed") != 0)
		c4fm_tx_key(true);
	for (int i = 0; i < 5; i++) {
		in.ptt = G_TX_ON;
		in.now_ms += 20;
		c4fm_tx_pass(&in);
	}
	ui_poll();
	lv_timer_handler();
}

static void c4fm_play(const char *path)
{
	const struct c4fm_host h = { 0 };
	int16_t in[480];
	float x[480];
	FILE *f = fopen(path, "rb");
	size_t n;

	if (f == NULL)
		return;
	c4fm_init(&h);
	c4fm_start(0);
	while ((n = fread(in, sizeof(in[0]), 480, f)) > 0) {
		for (size_t i = 0; i < n; i++)
			x[i] = (float)in[i] / 32768.0f;
		c4fm_feed(x, n, 48000, 255);
	}
	fclose(f);
	ui_poll();
	lv_timer_handler();
}

int main(int argc, char **argv)
{
	struct ui_ops ops;
	struct ui_font_data font;
	lv_display_t *d;
	void *dbuf;
	const char *what = argc > 5 ? argv[5] : "";
	char err[256];
	int i;

	if (argc < 3) {
		fprintf(stderr, "usage: %s <font.ttf> <out.ppm> [width] [height] [mode|keypad|text|vol|tx|refuse1|refuse2|dv|dvrx|dvinfo|fdv|c4fm|c4set|c4heard|lines]\n", argv[0]);
		return EXIT_FAILURE;
	}
	G.w = argc > 3 ? (int32_t)strtol(argv[3], NULL, 10) : 480;
	G.h = argc > 4 ? (int32_t)strtol(argv[4], NULL, 10) : 960;
	G.step = 100;
	G.tx = strcmp(what, "tx") == 0;
	G.refusing = strcmp(what, "refuse1") == 0 ? 1 : strcmp(what, "refuse2") == 0 ? 2 : 0;
	G.dv = strcmp(what, "dv") == 0 || strcmp(what, "dvrx") == 0 || strcmp(what, "dvinfo") == 0;
	// UI_PREVIEW_RIG=rigs/IC-785x.rig: another rig (2026-12-14: the ANT tag)
	G.rig_ok = rigfile_load(&G.rig, getenv("UI_PREVIEW_RIG") != NULL ? getenv("UI_PREVIEW_RIG") : "rigs/X6100.rig",
			err, sizeof(err)) == 0;
	fake_state();

	memset(&font, 0, sizeof(font));
	font.ttf = read_file(argv[1], &font.len);
	// A monospace font as the app on Android uses (UI_PREVIEW_MONO=path), else argv[1]
	if (getenv("UI_PREVIEW_MONO") != NULL)
		font.mono = read_file(getenv("UI_PREVIEW_MONO"), &font.mono_len);
	if (font.ttf == NULL) {
		fprintf(stderr, "cannot read font %s\n", argv[1]);
		return EXIT_FAILURE;
	}

	lv_init();
	lv_tick_set_cb(tick_ms);
	G.fb = calloc((size_t)G.w * (size_t)G.h, 2);
	dbuf = malloc((size_t)G.w * (size_t)G.h * 2u);
	d = lv_display_create(G.w, G.h);
	lv_display_set_color_format(d, LV_COLOR_FORMAT_RGB565);
	lv_display_set_buffers(d, dbuf, NULL, (uint32_t)((size_t)G.w * (size_t)G.h * 2u),
			LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(d, flush);

	memset(&ops, 0, sizeof(ops));
	ops.get_state = op_get_state;
	ops.get_info = op_get_info;
	ops.get_scope_row = op_get_scope_row;
	ops.get_rig = op_get_rig;
	ops.set_freq = op_set_freq;
	ops.tune = op_tune;
	ops.set_mode = op_set_mode;
	ops.set_value = op_set_value;
	ops.get_value = op_get_value;
	ops.power = op_power;
	ops.set_span = op_set_span;
	ops.set_step = op_set_step;
	ops.get_step = op_get_step;
	ops.set_lock = op_set_lock;
	ops.get_lock = op_get_lock;
	ops.set_volume = op_set_volume;
	ops.set_rx_gain = op_set_rx_gain;
	ops.ptt = op_ptt;
	ops.set_dv_tx = op_set_dv_tx;
	ops.ptt_heartbeat = op_i;
	ops.atu_tune = op_i;

	// UI_PREVIEW_STATE=path: the app's state file (2026-12-16: learned access repeaters)
	if (getenv("UI_PREVIEW_STATE") != NULL)
		ui_set_state_path(getenv("UI_PREVIEW_STATE"));
	// UI_PREVIEW_REC=dir: C4FM recordings go there
	if (getenv("UI_PREVIEW_REC") != NULL)
		ui_set_rec_dir(getenv("UI_PREVIEW_REC"));
	if (ui_create(d, &ops, &font, 0, 0) != 0) {
		fprintf(stderr, "ui_create failed\n");
		return EXIT_FAILURE;
	}

	for (i = 0; i < 1500; i++) {
		ui_poll();
		lv_timer_handler();
	}

	// UI_PREVIEW_C4FM=raw 48 kHz 16-bit mono: C4FM receive on it, its lines and heard list (2027-01-02)
	if (getenv("UI_PREVIEW_C4FM") != NULL)
		c4fm_play(getenv("UI_PREVIEW_C4FM"));
	// UI_PREVIEW_C4TX=armed|over|test: C4FM transmit in that state (needs make preview MBE=1);
	// UI_PREVIEW_CALL="": without a call sign, refused
	if (getenv("UI_PREVIEW_C4TX") != NULL)
		c4fm_tx_show(getenv("UI_PREVIEW_C4TX"), getenv("UI_PREVIEW_CALL") != NULL ? getenv("UI_PREVIEW_CALL") : "PA3ABC");

	if (strcmp(what, "mode") == 0) {
		const char *names[8];
		size_t k;

		for (k = 0; k < G.rig.n_modes && k < 8; k++)
			names[k] = G.rig.modes[k].name;
		ui_chooser_open("Mode", names, k, 1, NULL, NULL);
	} else if (G.dv && strcmp(what, "dv") == 0) {
		ui_dv_routes_open();
	} else if (G.dv && strcmp(what, "dvinfo") == 0) {
		ui_dv_details_open();
	} else if (strcmp(what, "text") == 0) {
		ui_text_open("New reflector", "REF030C", 8, NULL, NULL);
	} else if (strcmp(what, "vol") == 0) {
		ui_set_rx_gain(800);
		ui_volume_open();
	} else if (strcmp(what, "fdv") == 0) {
		ui_fdv_menu_open();	/* FreeDV (2026-12-24): the menu; its lines over the spectrum need RADE running */
	} else if (strcmp(what, "c4fm") == 0) {
		ui_c4fm_menu_open();
	} else if (strcmp(what, "c4set") == 0) {
		ui_c4fm_txset_open();
	} else if (strcmp(what, "c4heard") == 0) {
		ui_c4fm_heard_open();
	} else if (strcmp(what, "keypad") == 0) {
		ui_keypad_open("F-INP (MHz)", NULL, NULL);
	}
	lv_obj_invalidate(lv_screen_active());
	lv_refr_now(d);

	if (write_ppm(argv[2]) != 0) {
		fprintf(stderr, "cannot write %s\n", argv[2]);
		return EXIT_FAILURE;
	}
	printf("wrote %s (%dx%d)\n", argv[2], (int)G.w, (int)G.h);
	ui_destroy();
	return EXIT_SUCCESS;
}
