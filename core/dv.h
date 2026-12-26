// SPDX-License-Identifier: GPL-3.0-or-later
//
// D-STAR routes (core addition 64): the UR / R1 / R2 call signs a route needs, from the
// local repeater as the rig has it in R1 ("PI1UTR B"). Each field is 8 characters, upper
// case, space padded, as the rig's 1F 01 (UR, R1, R2). Routes:
//
//	local CQ	UR CQCQCQ	R1 repeater	R2 blank
//	gateway CQ	UR CQCQCQ	R1 repeater	R2 repeater's gateway ("PI1UTR G")
//	call		UR the call	R1 repeater	R2 gateway
//	repeater	UR /PI1ALKB	R1 repeater	R2 gateway	(another repeater, its module)
//	link		UR REF030CL	R1 repeater	R2 gateway	(reflector, module, L)
//	unlink / info / echo	UR "       U" / "       I" / "       E", R1, R2 gateway
//

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DV_FIELD	8

enum dv_route {
	DV_NONE,
	DV_LOCAL,
	DV_GATEWAY,
	DV_CALL,
	DV_REPEATER,
	DV_LINK,
	DV_UNLINK,
	DV_INFO,
	DV_ECHO
};

struct dv_calls {
	char ur[DV_FIELD + 1];
	char r1[DV_FIELD + 1];
	char r2[DV_FIELD + 1];
};

//
// Fields
//

// Text to an 8-character field: upper case, space padded, cut at 8
void dv_field(char out[DV_FIELD + 1], const char *text);

// The local repeater's gateway: its call and G in the 8th place; false when rpt is no
// repeater (no module letter in the 8th place)
bool dv_gateway_of(const char *rpt, char out[DV_FIELD + 1]);

//
// Routes
//

// A route's three fields. rpt: the local repeater (R1). target: the call (DV_CALL), the
// repeater "PI1ALK B" or "PI1ALKB" (DV_REPEATER), the reflector "REF030 C" or "REF030C"
// (DV_LINK); NULL for the others. 0, or -1 when rpt or target do not fit
int dv_route_make(enum dv_route kind, const char *rpt, const char *target, struct dv_calls *out);

// What a UR / R2 pair is (learning routes from the rig): the kind and, for DV_CALL,
// DV_REPEATER and DV_LINK, the target as dv_route_make takes it ("PI1ALK B", "REF030 C")
enum dv_route dv_route_of(const char *ur, const char *r2, char target[DV_FIELD + 1]);

// A route kind's name for a list ("Local CQ", "Gateway CQ", ...)
const char *dv_route_name(enum dv_route kind);

// Addition 75: the route UR / R1 / R2 make, as one line ("Gateway CQ via PI1UTR B",
// "Reflector REF030 C via PI1UTR B"); DV_NONE and "" when UR is empty. Unlink, Info and
// Echo are commands to the repeater (dv_route_is_command): clients mark them
enum dv_route dv_route_text(const char *ur, const char *r1, const char *r2, char *out, size_t size);
bool dv_route_is_command(enum dv_route kind);

//
// The book (addition 65): the repeaters, reflectors and calls used, learned from what the
// rig transmits with (its own DR mode or a client's route), newest first, so a client
// offers them again. Kept by the client (wfba2.conf, the app's state file) as text:
// "PI1UTR B,PI1ALK B"
//

#define DV_BOOK_N	12		/* entries per list */

enum dv_list {
	DV_LIST_RPT,		/* repeaters with their module: "PI1ALK B" (the local ones too) */
	DV_LIST_REF,		/* reflectors with their module: "REF030 C" */
	DV_LIST_CALL,		/* calls: "PA3MET  " */
	DV_LISTS
};

struct dv_book {
	char e[DV_LISTS][DV_BOOK_N][DV_FIELD + 1];
	int n[DV_LISTS];
};

// An entry to the front of a list (moved there if it is in it already, the oldest dropped
// when the list is full); false when it was at the front already or is empty
bool dv_book_add(struct dv_book *b, enum dv_list list, const char *entry);

// What the rig transmits with: R1 to the repeaters, the route's target to its list. True
// when the book changed
bool dv_book_learn(struct dv_book *b, const char *ur, const char *r1, const char *r2);

// Addition 76: text typed by hand into an entry of the list: "REF030C" / "ref030 c" ->
// "REF030 C" (the module 8th), a call -> "PA3XYZ  "; false when empty, or a repeater /
// reflector without a module letter at the end
bool dv_book_entry(enum dv_list list, const char *text, char out[DV_FIELD + 1]);

// Addition 77: a latitude (lat true) or longitude in degrees and minutes to 0.001, as the
// rig shows it: "52 05.123N", "005 07.456E"
void dv_coord(double v, bool lat, char *out, size_t size);

// One list as "PI1UTR B,PI1ALK B" (into out, size bytes), and back
void dv_book_format(const struct dv_book *b, enum dv_list list, char *out, size_t size);
void dv_book_parse(struct dv_book *b, enum dv_list list, const char *text);

//
// Addition 70: a D-PRS position as the rig gives it (20 03 read with 02 00, after the
// data number): call / SSID (9), symbol (2), latitude (5: dd mm .mm m(0) 0N), longitude
// (6: 0d dd mm .mm m(0) 0E), altitude (4: 0.1 m BCD, then 0 and the sign), course (2: BCD
// degrees), speed (3: BCD 0.1 km/h), date (7: BCD yyyymmddHHMMSS). FF in an item: not in
// the data (Icom's CI-V reference, IC-7110 pages 26 and 29)
//

struct dv_position {
	char call[10];
	char symbol[3];
	double lat;		/* degrees, north positive */
	double lon;		/* degrees, east positive */
	bool alt_valid;
	double alt_m;
	int course;		/* degrees, -1 none */
	int speed_tenths;	/* 0.1 km/h, -1 none */
	char time[20];		/* "2026-12-11 21:59:51", "" none */
};

// The position from d (n bytes, from the call sign on); false when too short, or FF where
// the latitude / longitude should be (no position heard)
bool dv_position_parse(const uint8_t *d, size_t n, struct dv_position *out);

// The Maidenhead locator of a position, 6 characters ("JO22NC")
void dv_locator(double lat, double lon, char out[7]);

//
// Addition 71: the rig's own position (23 00): the same fields as a D-PRS position from
// the latitude on (latitude 5, longitude 6, altitude 4, course 2, speed 3, date 7); call
// and symbol empty. False when too short or no fix (FF)
//
bool dv_fix_parse(const uint8_t *d, size_t n, struct dv_position *out);

// The centre of a Maidenhead locator (4, 6 or 8 characters, either case); false if not one
bool dv_locator_pos(const char *loc, double *lat, double *lon);
void dv_locator_text(const char *in, char *out, size_t n);	/* as it is written: JO22ma; n >= 9 */

// Great circle distance (km) and the initial bearing (degrees from north, 0-359) from one
// position to another
void dv_distance(double lat1, double lon1, double lat2, double lon2, double *km, int *bearing);
