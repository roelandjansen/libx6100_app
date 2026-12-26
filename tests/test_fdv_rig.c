// SPDX-License-Identifier: GPL-3.0-or-later
//
// core/fdv_rig (addition 95): USB-D, FIL2 and the 1.2 kHz roofing filter while RADE V2
// receives, against a made-up rig: with one roofing filter for all, and with one a FIL.
//

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/fdv_rig.h"

static int G_FAILS;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d (%s): CHECK failed: %s\n", __FILE__, __LINE__, G_WHAT, #cond); \
		G_FAILS++; \
	} \
} while (0)

//
// The rig: what it is set to shows 100 ms later in the state
//

#define C_LSB	0
#define C_USB	1
#define C_CW	2
#define C_DV	3
#define C_FM	4

#define C_40M	7177000u
#define C_30M	10120000u
#define C_20M	14236000u
#define C_2M	145500000u

static const char *const C_NAMES[] = { "LSB", "USB", "CW", "DV", "FM" };

struct rx {
	uint64_t hz;
	int mode;
	int data;
	int fil;
	int roof[2][4];		/* [data][fil] */
};

static const char *G_WHAT = "";
static bool G_PER_FIL;
static bool G_DEAF;		/* takes no mode */
static struct rx G_RX[2];
static int G_WIDTH2;
static int G_SETS;
static int G_AT_END;
static struct radio_state G_ST;
static struct rig_def G_DEF;
static struct fdv_status G_FS;
static bool G_UP;
static int64_t G_NOW;

static int *roof_of(struct rx *r)
{
	return G_PER_FIL ? &r->roof[r->data][r->fil] : &r->roof[0][0];
}

static int set_mode(int slot, int num, int data, int filter, bool at_end)
{
	G_SETS++;
	G_AT_END += at_end;
	if (!G_DEAF) {
		G_RX[slot].mode = num;
		G_RX[slot].data = data;
		G_RX[slot].fil = filter;
	}
	return 0;
}

static int set_value(int slot, const char *type, int value, bool at_end)
{
	G_SETS++;
	G_AT_END += at_end;
	CHECK(strcmp(type, "Roofing Filter") == 0);
	*roof_of(&G_RX[slot]) = value;
	return 0;
}

static void run(int ms)
{
	for (int t = 0; t < ms; t += 100) {
		struct fdv_rig_in in = { G_UP, &G_ST, &G_DEF, { 0, 1 }, &G_FS, G_NOW };

		fdv_rig_pass(&in);
		G_NOW += 100;
		for (int i = 0; i < 2; i++) {
			struct radio_mode *m = &G_ST.rx[i].mode[0];

			m->valid = true;
			G_ST.rx[i].freq_valid[0] = true;
			G_ST.rx[i].freq_hz[0] = G_RX[i].hz;
			m->num = G_RX[i].mode;
			m->data = G_RX[i].data;
			m->filter = G_RX[i].fil;
			snprintf(m->name, sizeof(m->name), "%s", C_NAMES[G_RX[i].mode]);
			G_ST.rx[i].roofing = (struct radio_value){ true, *roof_of(&G_RX[i]) };
			G_ST.rx[i].filter_width = (struct radio_value){ true, G_RX[i].fil == 2 ? G_WIDTH2 : 3000 };
		}
	}
}

static bool is(int rx, int mode, int data, int fil)
{
	return G_RX[rx].mode == mode && G_RX[rx].data == data && G_RX[rx].fil == fil;
}

static void fresh(const char *what, bool per_fil)
{
	const struct fdv_rig_host h = { set_mode, set_value, NULL };

	G_WHAT = what;
	G_PER_FIL = per_fil;
	G_DEAF = false;
	G_WIDTH2 = 1200;
	memset(&G_ST, 0, sizeof(G_ST));
	G_ST.receivers = 2;
	for (int i = 0; i < 2; i++) {
		G_RX[i] = (struct rx){ C_40M, C_LSB, 0, 1, { { 1, 1, 1, 1 }, { 2, 2, 2, 2 } } };
		G_RX[i].roof[0][0] = 1;
	}
	G_FS = (struct fdv_status){ .v2 = true };
	G_UP = true;
	G_SETS = 0;
	G_AT_END = 0;
	fdv_rig_init(&h);
	fdv_rig_set_key("a");
	fdv_rig_enable(true);
	run(500);
}

static void receive(bool on)
{
	G_FS.running = on;
	if (on)
		fdv_rig_press();
}

static void both(bool per_fil)
{
	char t[64];

	fresh("on and off", per_fil);
	receive(true);
	run(3000);
	CHECK(is(0, C_USB, 1, 2) && *roof_of(&G_RX[0]) == 3 && is(1, C_LSB, 0, 1));
	CHECK(!fdv_rig_text(t, sizeof(t)) && strcmp(t, "USB-D FIL2 1200 Hz, roofing 1.2 kHz") == 0);
	receive(false);
	run(2000);
	CHECK(is(0, C_LSB, 0, 1) && G_RX[0].roof[0][0] == 1 && G_RX[0].roof[1][2] == 2);
	CHECK(!fdv_rig_text(t, sizeof(t)) && t[0] == '\0');

	fresh("off again at once", per_fil);
	receive(true);
	run(1500);	/* the roofing filter just set, not read back */
	receive(false);
	run(100);
	receive(true);	/* pressed again while the rig still shows USB-D */
	run(3000);
	CHECK(is(0, C_USB, 1, 2));
	receive(false);
	run(3000);
	CHECK(is(0, C_LSB, 0, 1) && G_RX[0].roof[0][0] == 1 && G_RX[0].roof[1][2] == 2);

	fresh("option off, restored, V1", per_fil);
	fdv_rig_enable(false);
	receive(true);
	run(2000);
	fdv_rig_enable(true);
	G_FS.running = false;
	run(200);
	G_FS.running = true;	/* RECEIVE restored at a connect: no press */
	run(2000);
	G_FS.v2 = false;
	fdv_rig_press();
	run(2000);
	CHECK(G_SETS == 0);
	G_FS.v2 = true;
	run(3000);
	CHECK(is(0, C_USB, 1, 2));
	G_FS.v2 = false;
	run(2000);
	CHECK(is(0, C_LSB, 0, 1) && G_RX[0].roof[0][0] == 1);

	fresh("another mode by hand", per_fil);
	receive(true);
	run(3000);
	G_RX[0].mode = C_CW;
	G_RX[0].data = 0;
	G_RX[0].fil = 3;
	run(3000);
	CHECK(is(0, C_CW, 0, 3) && *roof_of(&G_RX[0]) == 1);
	receive(false);
	run(3000);
	CHECK(is(0, C_CW, 0, 3) && *roof_of(&G_RX[0]) == 1);

	fresh("MAIN to SUB", per_fil);
	G_RX[1].mode = C_CW;
	receive(true);
	run(3000);
	G_FS.rx = 1;
	fdv_rig_press();
	run(4000);
	CHECK(is(0, C_LSB, 0, 1) && is(1, C_USB, 1, 2));
	receive(false);
	run(2000);
	CHECK(is(0, C_LSB, 0, 1) && is(1, C_CW, 0, 1));

	fresh("disconnect", per_fil);
	receive(true);
	run(3000);
	G_AT_END = 0;
	fdv_rig_end();
	CHECK(G_AT_END == 2 && is(0, C_LSB, 0, 1) && G_RX[0].roof[0][0] == 1 && G_RX[0].roof[1][2] == 2);
	G_UP = false;
	run(1000);
	G_UP = true;	/* connected again, RECEIVE still on: not pressed */
	run(3000);
	CHECK(is(0, C_LSB, 0, 1));

	fresh("link lost", per_fil);
	receive(true);
	run(3000);
	G_UP = false;
	run(5000);
	G_FS.running = false;	/* RECEIVE off while the link was away */
	run(1000);
	CHECK(is(0, C_USB, 1, 2));
	fdv_rig_end();		/* the dead session closed: nothing can go out */
	G_UP = true;
	run(2000);
	CHECK(is(0, C_LSB, 0, 1) && G_RX[0].roof[0][0] == 1);

	fresh("link lost, another rig", per_fil);
	receive(true);
	run(3000);
	G_UP = false;
	run(1000);
	G_FS.running = false;
	fdv_rig_set_key("b");
	G_RX[0].mode = C_CW;
	G_UP = true;
	G_SETS = 0;
	run(3000);
	CHECK(G_SETS == 0);
}

// The rig on another band, as a band key brings it: frequency, mode, data, filter
static void go(uint64_t hz, int mode, int data, int fil)
{
	G_RX[0].hz = hz;
	G_RX[0].mode = mode;
	G_RX[0].data = data;
	G_RX[0].fil = fil;
}

static void bands(bool per_fil)
{
	fresh("bands: 40, 20, off, 40", per_fil);
	receive(true);
	run(3000);
	go(C_20M, C_USB, 0, 1);
	run(4000);
	CHECK(is(0, C_USB, 1, 2) && *roof_of(&G_RX[0]) == 3);
	receive(false);
	run(3000);
	CHECK(is(0, C_USB, 0, 1) && G_RX[0].roof[0][0] == 1 && G_RX[0].roof[1][2] == 2);
	go(C_40M, C_USB, 1, 2);	/* as it was left */
	run(3000);
	CHECK(is(0, C_LSB, 0, 1));

	fresh("bands: 40, 20, 40, off, 20", per_fil);
	receive(true);
	run(3000);
	go(C_20M, C_USB, 0, 1);
	run(4000);
	go(C_40M, C_USB, 1, 2);
	run(4000);
	CHECK(is(0, C_USB, 1, 2));
	receive(false);
	run(3000);
	CHECK(is(0, C_LSB, 0, 1));
	go(C_20M, C_USB, 1, 2);
	run(3000);
	CHECK(is(0, C_USB, 0, 1));

	fresh("bands: the mode after the frequency", per_fil);
	receive(true);
	run(3000);
	G_RX[0].hz = C_20M;
	run(700);
	go(C_20M, C_CW, 0, 3);
	run(4000);
	CHECK(is(0, C_USB, 1, 2));
	receive(false);
	run(3000);
	CHECK(is(0, C_CW, 0, 3));

	fresh("bands: stepped through", per_fil);
	receive(true);
	run(3000);
	go(C_30M, C_CW, 0, 3);
	run(300);
	go(C_20M, C_USB, 0, 1);
	run(4000);
	CHECK(is(0, C_USB, 1, 2));
	receive(false);
	run(3000);
	CHECK(is(0, C_USB, 0, 1));

	fresh("bands: tuned there in USB-D", per_fil);
	receive(true);
	run(3000);
	G_RX[0].hz = C_20M;
	run(4000);
	CHECK(is(0, C_USB, 1, 2));
	receive(false);
	run(3000);
	CHECK(is(0, C_LSB, 0, 1));

	fresh("bands: a USB-D FIL1 of its own", per_fil);
	receive(true);
	run(3000);
	go(C_20M, C_USB, 1, 1);
	run(4000);
	CHECK(is(0, C_USB, 1, 2));
	receive(false);
	run(3000);
	CHECK(is(0, C_USB, 1, 1));

	fresh("bands: FM left alone", per_fil);
	receive(true);
	run(3000);
	go(C_2M, C_FM, 0, 1);
	run(4000);
	CHECK(is(0, C_FM, 0, 1) && *roof_of(&G_RX[0]) == 1);
	go(C_40M, C_USB, 1, 2);
	run(4000);
	CHECK(is(0, C_USB, 1, 2) && *roof_of(&G_RX[0]) == 3);
	receive(false);
	run(3000);
	CHECK(is(0, C_LSB, 0, 1) && G_RX[0].roof[0][0] == 1);

	fresh("bands: off while it moves", per_fil);
	receive(true);
	run(3000);
	go(C_20M, C_USB, 0, 1);
	run(300);
	receive(false);
	run(3000);
	CHECK(is(0, C_USB, 0, 1) && *roof_of(&G_RX[0]) == 1);

	fresh("bands: disconnect while it moves", per_fil);
	receive(true);
	run(3000);
	go(C_20M, C_USB, 0, 1);
	run(300);
	fdv_rig_end();
	CHECK(is(0, C_USB, 0, 1) && *roof_of(&G_RX[0]) == 1);

	fresh("bands: disconnect on the next one", per_fil);
	receive(true);
	run(3000);
	go(C_20M, C_CW, 0, 3);
	run(4000);
	fdv_rig_end();
	CHECK(is(0, C_CW, 0, 3));

	fresh("bands: back elsewhere on it", per_fil);
	receive(true);
	run(3000);
	go(C_20M, C_USB, 0, 1);
	run(4000);
	receive(false);
	run(3000);
	go(C_40M + 1000, C_USB, 1, 2);	/* not where RADE left it: chosen so */
	run(4000);
	CHECK(is(0, C_USB, 1, 2));
}

int main(void)
{
	char t[64];
	static const uint64_t C_BANDS[][2] = { { 7000000, 7300000 }, { 10100000, 10150000 }, { 14000000, 14350000 },
		{ 144000000, 148000000 } };

	G_DEF.n_modes = 5;
	G_DEF.n_bands = 4;
	for (int i = 0; i < 4; i++) {
		G_DEF.bands[i].start = C_BANDS[i][0];
		G_DEF.bands[i].end = C_BANDS[i][1];
	}
	G_DEF.n_filters = 3;
	for (int i = 0; i < 5; i++) {
		G_DEF.modes[i].num = i;
		snprintf(G_DEF.modes[i].name, sizeof(G_DEF.modes[i].name), "%s", C_NAMES[i]);
	}
	G_DEF.n_cmds = 1;
	snprintf(G_DEF.cmds[0].type, sizeof(G_DEF.cmds[0].type), "Roofing Filter");
	G_DEF.cmds[0].max = 3;
	G_DEF.cmds[0].get = true;
	G_DEF.cmds[0].set = true;
	both(false);
	both(true);
	bands(false);
	bands(true);

	fresh("FIL2 of another width", false);
	G_WIDTH2 = 500;
	receive(true);
	run(3000);
	CHECK(fdv_rig_text(t, sizeof(t)) && strcmp(t, "FIL2 is 500 Hz, set 1.2k") == 0);
	G_WIDTH2 = 2400;
	run(200);
	CHECK(fdv_rig_text(t, sizeof(t)));

	fresh("USB-D not taken", false);
	G_DEAF = true;
	receive(true);
	run(5000);
	CHECK(fdv_rig_text(t, sizeof(t)) && strcmp(t, "USB-D FIL2 not taken") == 0);

	fresh("transmitting", false);
	G_ST.transmit = (struct radio_value){ true, 1 };
	receive(true);
	run(3000);
	CHECK(G_SETS == 0);
	G_ST.transmit.value = 0;
	run(3000);
	CHECK(is(0, C_USB, 1, 2));

	fresh("DV", false);
	G_RX[0].mode = C_DV;
	run(200);
	receive(true);
	run(3000);
	CHECK(G_SETS == 0);

	G_DEF.cmds[0].max = 2;	/* as the IC-7600: 3 kHz is the narrowest */
	fresh("no 1.2 kHz roofing", false);
	receive(true);
	run(3000);
	CHECK(is(0, C_USB, 1, 2) && *roof_of(&G_RX[0]) == 1);
	CHECK(!fdv_rig_text(t, sizeof(t)) && strcmp(t, "USB-D FIL2 1200 Hz") == 0);

	if (G_FAILS != 0) {
		fprintf(stderr, "test_fdv_rig: %d failed\n", G_FAILS);
		return EXIT_FAILURE;
	}
	printf("test_fdv_rig: ok\n");
	return EXIT_SUCCESS;
}
