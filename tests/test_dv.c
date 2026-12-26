// SPDX-License-Identifier: GPL-3.0-or-later
//
// D-STAR routes (core addition 64): each route's UR / R1 / R2 from the local repeater, and
// the routes told back from what the rig shows (an IC-9700 trace, 2026-12-10)
//

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/dv.h"
#include "core/dv_access.h"
#include "core/dv_card.h"
#include "model/radio_state.h"

static int G_FAILS;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
		G_FAILS++; \
	} \
} while (0)

static int route(enum dv_route kind, const char *target, const char *ur, const char *r1, const char *r2)
{
	struct dv_calls c;

	if (dv_route_make(kind, "PI1UTR B", target, &c) != 0)
		return -1;
	return strcmp(c.ur, ur) == 0 && strcmp(c.r1, r1) == 0 && strcmp(c.r2, r2) == 0 ? 0 : 1;
}

static void test_make(void)
{
	struct dv_calls c;
	char gw[DV_FIELD + 1];

	CHECK(dv_gateway_of("PI1UTR B", gw) && strcmp(gw, "PI1UTR G") == 0);
	CHECK(dv_gateway_of("pi1utr b", gw) && strcmp(gw, "PI1UTR G") == 0);
	CHECK(!dv_gateway_of("PI1UTR", gw));		/* no module */
	CHECK(!dv_gateway_of("PI1UTR G", gw));		/* a gateway is no repeater */
	CHECK(!dv_gateway_of("", gw));

	CHECK(route(DV_LOCAL, NULL, "CQCQCQ  ", "PI1UTR B", "        ") == 0);
	CHECK(route(DV_GATEWAY, NULL, "CQCQCQ  ", "PI1UTR B", "PI1UTR G") == 0);
	CHECK(route(DV_CALL, "pa3met", "PA3MET  ", "PI1UTR B", "PI1UTR G") == 0);
	CHECK(route(DV_REPEATER, "PI1ALK B", "/PI1ALKB", "PI1UTR B", "PI1UTR G") == 0);
	CHECK(route(DV_REPEATER, "PI1ALKB", "/PI1ALKB", "PI1UTR B", "PI1UTR G") == 0);
	CHECK(route(DV_REPEATER, "PI1AB C", "/PI1AB C", "PI1UTR B", "PI1UTR G") == 0);
	CHECK(route(DV_LINK, "REF030 C", "REF030CL", "PI1UTR B", "PI1UTR G") == 0);
	CHECK(route(DV_LINK, "XLX123B", "XLX123BL", "PI1UTR B", "PI1UTR G") == 0);
	CHECK(route(DV_UNLINK, NULL, "       U", "PI1UTR B", "PI1UTR G") == 0);
	CHECK(route(DV_INFO, NULL, "       I", "PI1UTR B", "PI1UTR G") == 0);
	CHECK(route(DV_ECHO, NULL, "       E", "PI1UTR B", "PI1UTR G") == 0);

	CHECK(route(DV_CALL, "", NULL, NULL, NULL) == -1);
	CHECK(route(DV_LINK, "REF030", NULL, NULL, NULL) == -1);	/* no module */
	CHECK(dv_route_make(DV_LOCAL, "        ", NULL, &c) == -1);	/* no repeater */
}

static void test_of(void)
{
	char t[DV_FIELD + 1];

	CHECK(dv_route_of("CQCQCQ  ", "        ", t) == DV_LOCAL);
	CHECK(dv_route_of("CQCQCQ  ", "PI1UTR G", t) == DV_GATEWAY);
	CHECK(dv_route_of("/PI1ALKB", "PI1UTR G", t) == DV_REPEATER && strcmp(t, "PI1ALK B") == 0);
	CHECK(dv_route_of("REF030CL", "PI1UTR G", t) == DV_LINK && strcmp(t, "REF030 C") == 0);
	CHECK(dv_route_of("       E", "PI1UTR G", t) == DV_ECHO);
	CHECK(dv_route_of("       U", "PI1UTR G", t) == DV_UNLINK);
	CHECK(dv_route_of("       I", "PI1UTR G", t) == DV_INFO);
	CHECK(dv_route_of("PA3MET  ", "PI1UTR G", t) == DV_CALL && strcmp(t, "PA3MET  ") == 0);
	CHECK(dv_route_of("        ", "        ", t) == DV_NONE);

	// Addition 75: the route as one line, for clients that show it all the time
	{
		char l[64];

		CHECK(dv_route_text("CQCQCQ  ", "PI1UTR B", "PI1UTR G", l, sizeof(l)) == DV_GATEWAY
			&& strcmp(l, "Gateway CQ via PI1UTR B") == 0);
		CHECK(dv_route_text("CQCQCQ  ", "PI1UTR B", "        ", l, sizeof(l)) == DV_LOCAL
			&& strcmp(l, "Local CQ via PI1UTR B") == 0);
		CHECK(dv_route_text("REF030CL", "PI1UTR B", "PI1UTR G", l, sizeof(l)) == DV_LINK
			&& strcmp(l, "Reflector REF030 C via PI1UTR B") == 0);
		CHECK(dv_route_text("PA3MET  ", "PI1UTR B", "PI1UTR G", l, sizeof(l)) == DV_CALL
			&& strcmp(l, "Call PA3MET via PI1UTR B") == 0);
		CHECK(dv_route_text("       E", "PI1UTR B", "PI1UTR G", l, sizeof(l)) == DV_ECHO
			&& strcmp(l, "Echo via PI1UTR B") == 0 && dv_route_is_command(DV_ECHO));
		CHECK(dv_route_text("CQCQCQ  ", "        ", "        ", l, sizeof(l)) == DV_LOCAL
			&& strcmp(l, "Local CQ") == 0);
		CHECK(dv_route_text("        ", "PI1UTR B", "PI1UTR G", l, sizeof(l)) == DV_NONE && l[0] == '\0');
		CHECK(!dv_route_is_command(DV_GATEWAY) && dv_route_is_command(DV_UNLINK) && dv_route_is_command(DV_INFO));

		// Addition 76: typed by hand into the book's form
		{
			char e[DV_FIELD + 1];

			CHECK(dv_book_entry(DV_LIST_REF, "REF030C", e) && strcmp(e, "REF030 C") == 0);
			CHECK(dv_book_entry(DV_LIST_REF, "ref030 c", e) && strcmp(e, "REF030 C") == 0);
			CHECK(dv_book_entry(DV_LIST_RPT, " PI1ALKB ", e) && strcmp(e, "PI1ALK B") == 0);
			CHECK(dv_book_entry(DV_LIST_CALL, "pa3xyz", e) && strcmp(e, "PA3XYZ  ") == 0);
			CHECK(!dv_book_entry(DV_LIST_REF, "REF030", e));	/* no module letter */
			CHECK(!dv_book_entry(DV_LIST_RPT, "B", e));
			CHECK(!dv_book_entry(DV_LIST_CALL, "  ", e));
		}

		// Addition 77: positions as the rig shows them
		{
			char p[24];

			dv_coord(52.0 + 5.123 / 60.0, true, p, sizeof(p));
			CHECK(strcmp(p, "52 05.123N") == 0);
			dv_coord(5.0 + 7.456 / 60.0, false, p, sizeof(p));
			CHECK(strcmp(p, "005 07.456E") == 0);
			dv_coord(-(33.0 + 51.5 / 60.0), true, p, sizeof(p));
			CHECK(strcmp(p, "33 51.500S") == 0);
			dv_coord(-(151.0 + 12.25 / 60.0), false, p, sizeof(p));
			CHECK(strcmp(p, "151 12.250W") == 0);
		}
	}
	CHECK(strcmp(dv_route_name(DV_GATEWAY), "Gateway CQ") == 0);
}

// Addition 65: the book, learned from UR / R1 / R2 (the IC-9700 trace's routes)
static void test_book(void)
{
	struct dv_book b;
	char t[256];

	memset(&b, 0, sizeof(b));
	CHECK(dv_book_learn(&b, "CQCQCQ  ", "PI1UTR B", "        "));		/* local CQ: the repeater */
	CHECK(!dv_book_learn(&b, "CQCQCQ  ", "PI1UTR B", "PI1UTR G"));	/* nothing new */
	CHECK(dv_book_learn(&b, "/PI1ALKB", "PI1UTR B", "PI1UTR G"));	/* another repeater */
	CHECK(b.n[DV_LIST_RPT] == 2 && strcmp(b.e[DV_LIST_RPT][0], "PI1ALK B") == 0);
	CHECK(dv_book_learn(&b, "REF030CL", "PI1UTR B", "PI1UTR G"));
	CHECK(b.n[DV_LIST_REF] == 1 && strcmp(b.e[DV_LIST_REF][0], "REF030 C") == 0);
	CHECK(dv_book_learn(&b, "PA3MET  ", "PI1UTR B", "PI1UTR G"));
	CHECK(b.n[DV_LIST_CALL] == 1 && strcmp(b.e[DV_LIST_CALL][0], "PA3MET  ") == 0);
	CHECK(!dv_book_learn(&b, "       E", "PI1UTR B", "PI1UTR G"));	/* R1 went back to the front with REF030CL */
	CHECK(strcmp(b.e[DV_LIST_RPT][0], "PI1UTR B") == 0 && b.n[DV_LIST_RPT] == 2);

	// Full: the oldest goes
	for (int i = 0; i < DV_BOOK_N + 2; i++) {
		char ref[16];

		snprintf(ref, sizeof(ref), "XLX%03d A", i);
		dv_book_add(&b, DV_LIST_REF, ref);
	}
	CHECK(b.n[DV_LIST_REF] == DV_BOOK_N);
	CHECK(strcmp(b.e[DV_LIST_REF][0], "XLX013 A") == 0);

	// Through the text and back
	dv_book_format(&b, DV_LIST_RPT, t, sizeof(t));
	CHECK(strcmp(t, "PI1UTR B,PI1ALK B") == 0);
	memset(&b, 0, sizeof(b));
	dv_book_parse(&b, DV_LIST_RPT, "PI1UTR B,pi1alk b,,TOOLONGXX,PI1XYZ C");
	CHECK(b.n[DV_LIST_RPT] == 3 && strcmp(b.e[DV_LIST_RPT][1], "PI1ALK B") == 0 &&
		strcmp(b.e[DV_LIST_RPT][2], "PI1XYZ C") == 0);
}

//
// Addition 70: a D-PRS position as Icom's CI-V reference lays it out: PA3XYZ-7 in
// Utrecht, 52 05.123 N 005 07.456 E, 12.3 m, course 090, 10.5 km/h, 2026-12-11 21:59:51
//

static double dabs(double x)
{
	return x < 0.0 ? -x : x;
}

static void test_position(void)
{
	static const uint8_t C_POS[] = {
		'P', 'A', '3', 'X', 'Y', 'Z', '-', '7', ' ', '/', '>',
		0x52, 0x05, 0x12, 0x30, 0x01,			/* latitude, north */
		0x00, 0x05, 0x07, 0x45, 0x60, 0x01,		/* longitude, east */
		0x00, 0x01, 0x23, 0x00,				/* 12.3 m */
		0x00, 0x90,					/* course 090 */
		0x00, 0x01, 0x05,				/* 10.5 km/h */
		0x20, 0x26, 0x12, 0x11, 0x21, 0x59, 0x51,	/* the date */
		0x05, 0x02, 0x03, 0x00				/* power, height, gain, directivity */
	};
	uint8_t south_west[sizeof(C_POS)];
	uint8_t none[sizeof(C_POS)];
	struct dv_position p;
	char loc[7];

	CHECK(dv_position_parse(C_POS, sizeof(C_POS), &p));
	CHECK(strcmp(p.call, "PA3XYZ-7") == 0 && strcmp(p.symbol, "/>") == 0);
	CHECK(dabs(p.lat - (52.0 + 5.123 / 60.0)) < 1e-6 && dabs(p.lon - (5.0 + 7.456 / 60.0)) < 1e-6);
	CHECK(p.alt_valid && dabs(p.alt_m - 12.3) < 1e-6);
	CHECK(p.course == 90 && p.speed_tenths == 105);
	CHECK(strcmp(p.time, "2026-12-11 21:59:51") == 0);
	dv_locator(p.lat, p.lon, loc);
	CHECK(strcmp(loc, "JO22NC") == 0);

	// South and west; a longitude over 100 degrees (the hundreds in the leading byte)
	memcpy(south_west, C_POS, sizeof(C_POS));
	south_west[15] = 0x00;
	south_west[16] = 0x01;
	south_west[21] = 0x00;
	CHECK(dv_position_parse(south_west, sizeof(south_west), &p));
	CHECK(p.lat < -52.0 && p.lon < -105.0 && p.lon > -106.0);

	// FF where the position should be: none; FF altitude, course, speed: those not given
	memset(none, 0xff, sizeof(none));
	CHECK(!dv_position_parse(none, sizeof(none), &p));
	memcpy(none, C_POS, 22);
	CHECK(dv_position_parse(none, sizeof(none), &p));
	CHECK(!p.alt_valid && p.course == -1 && p.speed_tenths == -1 && p.time[0] == '\0');

	dv_locator(-33.8688, 151.2093, loc);	/* Sydney */
	CHECK(strcmp(loc, "QF56OD") == 0);
}

//
// Addition 71: the own position (23 00, from the latitude on), a locator's centre, the
// distance and bearing (Utrecht to Amsterdam: some 35 km, north-north-west)
//

static void test_distance(void)
{
	static const uint8_t C_FIX[] = {
		0x52, 0x05, 0x12, 0x30, 0x01, 0x00, 0x05, 0x07, 0x45, 0x60, 0x01,
		0x00, 0x01, 0x23, 0x00, 0x00, 0x90, 0x00, 0x01, 0x05,
		0x20, 0x26, 0x12, 0x11, 0x21, 0x59, 0x51 };
	static const uint8_t C_NO_FIX[] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
		0xff, 0xff, 0xff, 0xff };
	struct dv_position p;
	double lat = 0.0;
	double lon = 0.0;
	double km = 0.0;
	int brg = -1;

	CHECK(dv_fix_parse(C_FIX, sizeof(C_FIX), &p));
	CHECK(dabs(p.lat - (52.0 + 5.123 / 60.0)) < 1e-6 && p.call[0] == '\0' && p.alt_valid);
	CHECK(!dv_fix_parse(C_NO_FIX, sizeof(C_NO_FIX), &p));

	CHECK(dv_locator_pos("JO22NC", &lat, &lon));
	CHECK(dabs(lon - 5.125) < 1e-3 && dabs(lat - 52.1042) < 1e-3);
	CHECK(dv_locator_pos("jo22", &lat, &lon) && dabs(lon - 5.0) < 1e-9 && dabs(lat - 52.5) < 1e-9);
	CHECK(!dv_locator_pos("JO2", &lat, &lon) && !dv_locator_pos("ZZ22", &lat, &lon));
	{	// As it is written (2026-12-26): JO22ma, whatever was typed; also in place
		static const char *const C_T[][2] = { { "JO22MA", "JO22ma" }, { "jo22ma", "JO22ma" }, { "jo22", "JO22" },
			{ " Jo 22-Ma 35x", "JO22ma35" }, { "JO22MA35", "JO22ma35" }, { "", "" } };
		char g[9];

		for (size_t i = 0; i < sizeof(C_T) / sizeof(C_T[0]); i++) {
			dv_locator_text(C_T[i][0], g, sizeof(g));
			CHECK(strcmp(g, C_T[i][1]) == 0);
			dv_locator_text(g, g, sizeof(g));
			CHECK(strcmp(g, C_T[i][1]) == 0);
		}
	}

	dv_distance(52.0 + 5.123 / 60.0, 5.0 + 7.456 / 60.0, 52.3676, 4.9041, &km, &brg);
	CHECK(km > 34.0 && km < 36.0 && brg >= 330 && brg <= 338);
	dv_distance(52.3676, 4.9041, 52.0 + 5.123 / 60.0, 5.0 + 7.456 / 60.0, &km, &brg);
	CHECK(brg >= 150 && brg <= 158);
	dv_distance(52.0, 5.0, 52.0, 5.0, &km, &brg);
	CHECK(km < 1e-6);
}

// Addition 78: the caller card's fields and timing (open on a receive start or a new caller
// heard while connected, hold after the last receiving pass, closed by hand till the next)
static void test_card(void)
{
	static struct radio_state st;
	dv_card_timer_t t;
	dv_card_t c;

	memset(&st, 0, sizeof(st));
	memset(&t, 0, sizeof(t));
	CHECK(!dv_card_make(&st, &c) && !dv_card_due(&t, &st, 0, DV_CARD_HOLD_S));

	// The first read after the connect: a caller from before, not shown
	st.dv.rx_valid = true;
	st.dv.rx_seq = 1;
	memcpy(st.dv.rx_call, "PJ4NX   ", 9);
	memcpy(st.dv.rx_note, "705 ", 5);
	memcpy(st.dv.rx_ur, "CQCQCQ  ", 9);
	memcpy(st.dv.rx_r1, "PI1UTR G", 9);
	CHECK(!dv_card_make(&st, &c) && !dv_card_due(&t, &st, 1000, DV_CARD_HOLD_S));

	// Receiving: heard now, the card opens and holds while receiving
	st.dv.rx_seen = true;
	st.dv.rx_status.valid = true;
	st.dv.rx_status.value = RADIO_DV_RX_VOICE | RADIO_DV_RX_SIGNAL;
	CHECK(dv_card_due(&t, &st, 2000, DV_CARD_HOLD_S) && dv_card_due(&t, &st, 9000, DV_CARD_HOLD_S));
	CHECK(dv_card_make(&st, &c) && strcmp(c.call, "PJ4NX /705") == 0 && c.receiving && strcmp(c.ur, "CQCQCQ") == 0);
	CHECK(!c.pos_valid && !c.dist_valid && c.tx_kind == DV_NONE);

	// Its own position (PJ4NX-2) and the rig's: position, locator, distance
	st.dv.gps_valid = true;
	snprintf(st.dv.gps_call, sizeof(st.dv.gps_call), "PJ4NX-2");
	st.dv.gps_lat = 12.0 + 9.630 / 60.0;
	st.dv.gps_lon = -(68.0 + 12.940 / 60.0);
	dv_locator(st.dv.gps_lat, st.dv.gps_lon, st.dv.gps_locator);
	st.dv.my_pos_valid = true;
	st.dv.my_lat = 52.021;
	st.dv.my_lon = 5.072;
	st.dv.tx_valid = true;
	memcpy(st.dv.ur, "CQCQCQ  ", 9);
	memcpy(st.dv.r1, "PI1UTR B", 9);
	memcpy(st.dv.r2, "        ", 9);
	CHECK(dv_card_make(&st, &c) && c.pos_valid && c.dist_valid && c.km > 7700.0 && c.km < 7900.0);
	CHECK(c.bearing >= 255 && c.bearing <= 275 && strcmp(c.locator, "FK52VD") == 0 && c.tx_kind == DV_LOCAL);
	CHECK(strstr(c.lat, "N") != NULL && strstr(c.lon, "W") != NULL);
	snprintf(st.dv.gps_call, sizeof(st.dv.gps_call), "PA3XYZ-7");	/* another station's: not the caller's */
	CHECK(dv_card_make(&st, &c) && !c.pos_valid && !c.dist_valid);

	// The transmission ends: held 10 s after the last receiving pass (9 s), then gone
	st.dv.rx_status.value = 0;
	CHECK(dv_card_due(&t, &st, 18999, DV_CARD_HOLD_S) && !dv_card_due(&t, &st, 19000, DV_CARD_HOLD_S));

	// Closed by hand while receiving: stays closed till the next transmission
	st.dv.rx_status.value = RADIO_DV_RX_VOICE;
	CHECK(dv_card_due(&t, &st, 30000, DV_CARD_HOLD_S));
	dv_card_close(&t);
	CHECK(!dv_card_due(&t, &st, 31000, DV_CARD_HOLD_S));
	st.dv.rx_status.value = 0;
	CHECK(!dv_card_due(&t, &st, 32000, DV_CARD_HOLD_S));
	st.dv.rx_status.value = RADIO_DV_RX_SIGNAL;
	CHECK(dv_card_due(&t, &st, 40000, DV_CARD_HOLD_S));

	// A new caller read (no status seen) opens it too; hold 0: never
	st.dv.rx_status.value = 0;
	dv_card_close(&t);
	st.dv.rx_seq = 2;
	CHECK(dv_card_due(&t, &st, 50000, DV_CARD_HOLD_S) && !dv_card_due(&t, &st, 60000, DV_CARD_HOLD_S));
	st.dv.rx_seq = 3;
	CHECK(!dv_card_due(&t, &st, 70000, 0));
}

// Addition 79: access repeaters learned from the rig, listed and kept
static void test_access(void)
{
	static struct radio_state st;
	struct dv_access_book b;
	struct dv_access a;
	char t[400];

	memset(&st, 0, sizeof(st));
	st.rx[0].mode[0].valid = true;
	snprintf(st.rx[0].mode[0].name, sizeof(st.rx[0].mode[0].name), "DV");
	st.rx[0].freq_valid[0] = true;
	st.rx[0].freq_hz[0] = 430475000;
	st.dv.tx_valid = true;
	snprintf(st.dv.ur, sizeof(st.dv.ur), "CQCQCQ  ");
	snprintf(st.dv.r1, sizeof(st.dv.r1), "PI1UTR B");
	snprintf(st.dv.r2, sizeof(st.dv.r2), "PI1UTR G");
	st.tx_split.valid = true;
	st.tx_split.value = 0x11;
	st.tx_dup_offset.valid = true;
	st.tx_dup_offset.value = 7600000;
	CHECK(dv_access_from(&st, &a));
	CHECK(strcmp(a.rpt, "PI1UTR B") == 0 && a.freq_hz == 430475000 && a.duplex == 1 && a.offset_hz == 7600000);
	dv_access_text(&a, t, sizeof(t));
	CHECK(strcmp(t, "PI1UTR B  430.4750 -7.6") == 0);

	// Not learned: simplex (a hotspot, or R1 left from before), no module, not DV
	st.tx_split.value = 0x10;
	CHECK(!dv_access_from(&st, &a));
	st.tx_split.value = 0x11;
	snprintf(st.dv.r1, sizeof(st.dv.r1), "PI1UTR  ");
	CHECK(!dv_access_from(&st, &a));
	snprintf(st.dv.r1, sizeof(st.dv.r1), "PI1UTR B");
	snprintf(st.rx[0].mode[0].name, sizeof(st.rx[0].mode[0].name), "FM");
	CHECK(!dv_access_from(&st, &a));
	snprintf(st.rx[0].mode[0].name, sizeof(st.rx[0].mode[0].name), "DV");
	// IC-9700 with SUB selected: rx[0] is SUB then, not learned
	st.receivers = 2;
	st.rx_selected.valid = true;
	st.rx_selected.value = 1;
	CHECK(!dv_access_from(&st, &a));
	// rx[0] MAIN always (Command29): still SUB's duplex read and 07, not learned
	st.rx_absolute = true;
	CHECK(!dv_access_from(&st, &a) && !dv_access_main_selected(&st));
	st.rx_absolute = false;
	st.rx_selected.value = 0;
	CHECK(dv_access_from(&st, &a));

	// The book: newest first, a repeater once, a change of frequency replaces it
	memset(&b, 0, sizeof(b));
	CHECK(dv_access_from(&st, &a) && dv_access_add(&b, &a));
	CHECK(!dv_access_add(&b, &a));
	snprintf(st.dv.r1, sizeof(st.dv.r1), "PI1ALK C");
	st.rx[0].freq_hz[0] = 145737500;
	st.tx_dup_offset.value = 600000;
	CHECK(dv_access_from(&st, &a) && dv_access_add(&b, &a));
	CHECK(b.n == 2 && strcmp(b.e[0].rpt, "PI1ALK C") == 0 && strcmp(b.e[1].rpt, "PI1UTR B") == 0);
	snprintf(st.dv.r1, sizeof(st.dv.r1), "PI1UTR B");
	st.rx[0].freq_hz[0] = 430500000;
	st.tx_dup_offset.value = 7600000;
	CHECK(dv_access_from(&st, &a) && dv_access_add(&b, &a));
	CHECK(b.n == 2 && strcmp(b.e[0].rpt, "PI1UTR B") == 0 && b.e[0].freq_hz == 430500000);

	// Kept: the state file's text and back
	dv_access_format(&b, t, sizeof(t));
	CHECK(strcmp(t, "PI1UTR B:430500000:-:7600000,PI1ALK C:145737500:-:600000") == 0);
	{
		struct dv_access_book c;

		dv_access_parse(&c, t);
		CHECK(c.n == 2 && memcmp(&c.e[0], &b.e[0], sizeof(c.e[0])) == 0 && memcmp(&c.e[1], &b.e[1], sizeof(c.e[1])) == 0);
		dv_access_parse(&c, "junk,PI1UTR B:0:-:7600000,PI2NOS A:439587500:+:9400000");
		CHECK(c.n == 1 && strcmp(c.e[0].rpt, "PI2NOS A") == 0 && c.e[0].duplex == 2);
	}

	// Full: the oldest goes
	memset(&b, 0, sizeof(b));
	for (int i = 0; i < DV_ACCESS_N + 2; i++) {
		snprintf(a.rpt, sizeof(a.rpt), "PI%dXX B", i);
		a.freq_hz = 430000000 + (uint64_t)i * 25000;
		CHECK(dv_access_add(&b, &a));
	}
	CHECK(b.n == DV_ACCESS_N && strcmp(b.e[0].rpt, "PI13XX B") == 0);
}

int main(void)
{
	test_make();
	test_of();
	test_book();
	test_position();
	test_distance();
	test_card();
	test_access();
	if (G_FAILS != 0) {
		fprintf(stderr, "test_dv: %d failure(s)\n", G_FAILS);
		return EXIT_FAILURE;
	}
	printf("test_dv: ok\n");
	return EXIT_SUCCESS;
}
