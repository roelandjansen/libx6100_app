// SPDX-License-Identifier: GPL-3.0-or-later
//
// D-STAR routes (core addition 64), see dv.h. Checked against an IC-9700 trace
// (2026-12-10): local CQ UR CQCQCQ / R1 PI1UTR B / R2 blank, gateway CQ R2 PI1UTR G,
// another repeater UR /PI1ALKB, echo UR "       E"
//

#include "core/dv.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

void dv_field(char out[DV_FIELD + 1], const char *text)
{
	size_t i = 0;

	for (; text != NULL && text[i] != '\0' && i < DV_FIELD; i++)
		out[i] = (char)toupper((unsigned char)text[i]);
	for (; i < DV_FIELD; i++)
		out[i] = ' ';
	out[DV_FIELD] = '\0';
}

// A call sign and a module from "PI1ALK B", "PI1ALKB", "REF030 C" or "REF030C": the call
// (3 to 6 characters, spaces dropped) and the module letter last; false otherwise
static bool call_module(const char *text, char call[7], char *module)
{
	char f[DV_FIELD + 1];
	size_t last;
	size_t n = 0;

	if (text == NULL)
		return false;
	dv_field(f, text);
	last = DV_FIELD;
	while (last > 0 && f[last - 1] == ' ')
		last--;
	if (last < 4 || !isalpha((unsigned char)f[last - 1]))
		return false;
	*module = f[last - 1];
	for (size_t i = 0; i + 1 < last && n < 6; i++)
		if (f[i] != ' ')
			call[n++] = f[i];
	call[n] = '\0';
	return n >= 3;
}

bool dv_gateway_of(const char *rpt, char out[DV_FIELD + 1])
{
	char f[DV_FIELD + 1];

	dv_field(f, rpt);
	if (f[0] == ' ' || !isalpha((unsigned char)f[7]) || f[7] == 'G')
		return false;
	memcpy(out, f, DV_FIELD);
	out[7] = 'G';
	out[DV_FIELD] = '\0';
	return true;
}

int dv_route_make(enum dv_route kind, const char *rpt, const char *target, struct dv_calls *out)
{
	char gw[DV_FIELD + 1];
	char call[7];
	char module = ' ';

	if (!dv_gateway_of(rpt, gw))
		return -1;
	dv_field(out->r1, rpt);
	memcpy(out->r2, gw, sizeof(gw));
	switch (kind) {
	case DV_LOCAL:
		dv_field(out->ur, "CQCQCQ");
		dv_field(out->r2, "");
		return 0;
	case DV_GATEWAY:
		dv_field(out->ur, "CQCQCQ");
		return 0;
	case DV_CALL:
		if (target == NULL || !isalnum((unsigned char)target[0]))
			return -1;
		dv_field(out->ur, target);
		return 0;
	case DV_REPEATER:
		// "/" and the call padded to 6, the module last: /PI1ALKB
		if (!call_module(target, call, &module))
			return -1;
		{
			char c[DV_FIELD + 1];

			dv_field(c, call);
			out->ur[0] = '/';
			memcpy(out->ur + 1, c, 6);
			out->ur[7] = module;
			out->ur[DV_FIELD] = '\0';
		}
		return 0;
	case DV_LINK:
		// The reflector padded to 6, the module, L: REF030CL
		if (!call_module(target, call, &module))
			return -1;
		dv_field(out->ur, call);
		out->ur[6] = module;
		out->ur[7] = 'L';
		return 0;
	case DV_UNLINK:
		dv_field(out->ur, "       U");
		return 0;
	case DV_INFO:
		dv_field(out->ur, "       I");
		return 0;
	case DV_ECHO:
		dv_field(out->ur, "       E");
		return 0;
	case DV_NONE:
	default:
		return -1;
	}
}

enum dv_route dv_route_of(const char *ur, const char *r2, char target[DV_FIELD + 1])
{
	char u[DV_FIELD + 1];
	char g[DV_FIELD + 1];

	dv_field(u, ur);
	dv_field(g, r2);
	dv_field(target, "");
	if (u[0] == ' ' && u[7] != ' ') {
		for (size_t i = 1; i < 7; i++)
			if (u[i] != ' ')
				return DV_NONE;
		return u[7] == 'U' ? DV_UNLINK : u[7] == 'I' ? DV_INFO : u[7] == 'E' ? DV_ECHO : DV_NONE;
	}
	if (strcmp(u, "CQCQCQ  ") == 0)
		return g[0] == ' ' ? DV_LOCAL : DV_GATEWAY;
	if (u[0] == '/') {
		// /PI1ALKB: the repeater as "PI1ALK B"
		memcpy(target, u + 1, 6);
		target[6] = ' ';
		target[7] = u[7];
		return isalpha((unsigned char)u[7]) ? DV_REPEATER : DV_NONE;
	}
	if (u[7] == 'L' && isalpha((unsigned char)u[6]) && u[0] != ' ') {
		// REF030CL: the reflector as "REF030 C"
		memcpy(target, u, 6);
		target[6] = ' ';
		target[7] = u[6];
		return DV_LINK;
	}
	if (isalnum((unsigned char)u[0])) {
		memcpy(target, u, DV_FIELD + 1);
		return DV_CALL;
	}
	return DV_NONE;
}

const char *dv_route_name(enum dv_route kind)
{
	static const char *const C_NAMES[] = {
		"-", "Local CQ", "Gateway CQ", "Call", "Repeater", "Reflector", "Unlink", "Info", "Echo"
	};

	return (size_t)kind < sizeof(C_NAMES) / sizeof(C_NAMES[0]) ? C_NAMES[kind] : "-";
}

//
// Addition 75 (2026-12-14): the route the rig transmits with as one line, for clients
// that show it all the time (the app, x6100_trx): "Gateway CQ via PI1UTR B",
// "Reflector REF030 C via PI1UTR B", "Call PA3XYZ via PI1UTR B", "Echo via PI1UTR B";
// without a repeater in R1 the route alone. Returns the kind, DV_NONE when UR is empty
//

enum dv_route dv_route_text(const char *ur, const char *r1, const char *r2, char *out, size_t size)
{
	char target[DV_FIELD + 1] = "";
	char rpt[DV_FIELD + 1];
	enum dv_route kind;
	size_t n;

	if (size == 0)
		return DV_NONE;
	out[0] = '\0';
	if (ur == NULL || r2 == NULL || ur[0] == '\0' || strspn(ur, " ") == strlen(ur))
		return DV_NONE;
	kind = dv_route_of(ur, r2, target);
	for (n = strlen(target); n > 0 && target[n - 1] == ' '; n--)
		target[n - 1] = '\0';
	dv_field(rpt, r1 != NULL ? r1 : "");
	for (n = strlen(rpt); n > 0 && rpt[n - 1] == ' '; n--)
		rpt[n - 1] = '\0';
	snprintf(out, size, "%s%s%s%s%s", dv_route_name(kind), target[0] != '\0' ? " " : "", target,
		rpt[0] != '\0' ? " via " : "", rpt);
	return kind;
}

// Addition 77 (2026-12-14): a latitude or longitude as the rig's GPS screen and wfba2 show
// it, degrees and minutes to 0.001: "52 05.123N", "005 07.456E"
void dv_coord(double v, bool lat, char *out, size_t size)
{
	const char h = lat ? (v < 0.0 ? 'S' : 'N') : (v < 0.0 ? 'W' : 'E');
	const double a = v < 0.0 ? -v : v;
	const int thou = (int)(a * 60000.0 + 0.5);	/* minutes in 0.001 */

	snprintf(out, size, "%0*d %02d.%03d%c", lat ? 2 : 3, thou / 60000, thou / 1000 % 60, thou % 1000, h);
}

// Addition 76 (2026-12-14): text typed by hand into a book entry. A repeater or reflector
// "REF030C", "REF030 C" or "ref030 c" -> "REF030 C" (call, module 8th); a call -> "PA3XYZ  ".
// False when empty, or a repeater / reflector without a module letter at the end
bool dv_book_entry(enum dv_list list, const char *text, char out[DV_FIELD + 1])
{
	char t[DV_FIELD + 4];
	size_t n;
	size_t i;

	if (text == NULL)
		return false;
	while (*text == ' ')
		text++;
	snprintf(t, sizeof(t), "%s", text);
	for (n = strlen(t); n > 0 && t[n - 1] == ' '; n--)
		t[n - 1] = '\0';
	for (i = 0; i < n; i++)
		t[i] = (char)toupper((unsigned char)t[i]);
	if (n == 0)
		return false;
	if (list == DV_LIST_CALL) {
		dv_field(out, t);
		return true;
	}
	if (!isalpha((unsigned char)t[n - 1]))
		return false;
	{
		const char module = t[n - 1];
		size_t c = n - 1;

		while (c > 0 && t[c - 1] == ' ')
			c--;	/* "REF030 C": the call before the space */
		if (c == 0 || c > DV_FIELD - 1)
			return false;
		snprintf(out, DV_FIELD + 1, "%-7.*s%c", (int)c, t, module);
	}
	return true;
}

// Addition 75: a route that is a command to the repeater, no QSO (Unlink, Info, Echo):
// a client marks it, so a call does not go out on it by mistake
bool dv_route_is_command(enum dv_route kind)
{
	return kind == DV_UNLINK || kind == DV_INFO || kind == DV_ECHO;
}

//
// The book (addition 65): repeaters, reflectors and calls used, newest first. See dv.h
//

bool dv_book_add(struct dv_book *b, enum dv_list list, const char *entry)
{
	char f[DV_FIELD + 1];
	int at;

	dv_field(f, entry);
	if (f[0] == ' ' || list < 0 || list >= DV_LISTS)
		return false;
	for (at = 0; at < b->n[list]; at++)
		if (strcmp(b->e[list][at], f) == 0)
			break;
	if (at == 0 && b->n[list] > 0)
		return false;		/* at the front already */
	if (at == b->n[list]) {
		if (b->n[list] < DV_BOOK_N)
			b->n[list]++;
		at = b->n[list] - 1;	/* the oldest drops out when full */
	}
	memmove(b->e[list][1], b->e[list][0], (size_t)at * sizeof(b->e[list][0]));
	memcpy(b->e[list][0], f, sizeof(f));
	return true;
}

bool dv_book_learn(struct dv_book *b, const char *ur, const char *r1, const char *r2)
{
	char target[DV_FIELD + 1];
	char gw[DV_FIELD + 1];
	bool changed = false;

	if (dv_gateway_of(r1, gw))
		changed |= dv_book_add(b, DV_LIST_RPT, r1);
	switch (dv_route_of(ur, r2, target)) {
	case DV_REPEATER:
		changed |= dv_book_add(b, DV_LIST_RPT, target);
		break;
	case DV_LINK:
		changed |= dv_book_add(b, DV_LIST_REF, target);
		break;
	case DV_CALL:
		changed |= dv_book_add(b, DV_LIST_CALL, target);
		break;
	default:
		break;
	}
	return changed;
}

void dv_book_format(const struct dv_book *b, enum dv_list list, char *out, size_t size)
{
	size_t n = 0;

	if (size == 0)
		return;
	out[0] = '\0';
	for (int i = 0; i < b->n[list] && n + DV_FIELD + 2 <= size; i++) {
		if (i > 0)
			out[n++] = ',';
		memcpy(out + n, b->e[list][i], DV_FIELD);
		n += DV_FIELD;
		out[n] = '\0';
	}
}

void dv_book_parse(struct dv_book *b, enum dv_list list, const char *text)
{
	const char *p = text;

	b->n[list] = 0;
	while (p != NULL && *p != '\0' && b->n[list] < DV_BOOK_N) {
		const char *comma = strchr(p, ',');
		const size_t len = comma != NULL ? (size_t)(comma - p) : strlen(p);
		char one[DV_FIELD + 1];

		if (len > 0 && len <= DV_FIELD) {
			memcpy(one, p, len);
			one[len] = '\0';
			dv_field(b->e[list][b->n[list]], one);
			if (b->e[list][b->n[list]][0] != ' ')
				b->n[list]++;
		}
		p = comma != NULL ? comma + 1 : NULL;
	}
}

//
// Addition 70: D-PRS position (see dv.h)
//

// One BCD digit pair, -1 when a nibble is not a digit (FF: not in the data)
static int bcd2(uint8_t b)
{
	if ((b >> 4) > 9 || (b & 0x0f) > 9)
		return -1;
	return (b >> 4) * 10 + (b & 0x0f);
}

// dd mm .mm m(0) [hundreds in the low nibble of a leading byte for the longitude]: degrees
static bool angle(const uint8_t *d, int hundreds, double *out)
{
	const int deg = bcd2(d[0]);
	const int min = bcd2(d[1]);
	const int frac = bcd2(d[2]);
	const int thou = (d[3] >> 4) <= 9 ? (d[3] >> 4) : -1;

	if (deg < 0 || min < 0 || min > 59 || frac < 0 || thou < 0 || hundreds < 0)
		return false;
	*out = (double)(hundreds * 100 + deg) + ((double)min + (double)(frac * 10 + thou) / 1000.0) / 60.0;
	return true;
}

bool dv_position_parse(const uint8_t *d, size_t n, struct dv_position *out)
{
	size_t i;

	memset(out, 0, sizeof(*out));
	out->course = -1;
	out->speed_tenths = -1;
	if (n < 22)
		return false;
	for (i = 0; i < 9; i++)
		out->call[i] = d[i] >= 0x20 && d[i] < 0x7f ? (char)d[i] : ' ';
	for (i = 9; i > 0 && out->call[i - 1] == ' '; i--)
		out->call[i - 1] = '\0';
	out->symbol[0] = d[9] >= 0x20 && d[9] < 0x7f ? (char)d[9] : ' ';
	out->symbol[1] = d[10] >= 0x20 && d[10] < 0x7f ? (char)d[10] : ' ';

	// Latitude d[11..15], longitude d[16..21]
	if (!angle(d + 11, 0, &out->lat) || (d[16] >> 4) != 0 || (d[16] & 0x0f) > 1 || !angle(d + 17, d[16] & 0x0f, &out->lon))
		return false;
	if ((d[15] & 0x0f) == 0)
		out->lat = -out->lat;		/* south */
	if ((d[21] & 0x0f) == 0)
		out->lon = -out->lon;		/* west */
	if (out->lat < -90.0 || out->lat > 90.0 || out->lon < -180.0 || out->lon > 180.0)
		return false;

	// Altitude d[22..25]: 10000 1000 / 100 10 / 1 0.1 m, then the sign
	if (n >= 26 && bcd2(d[22]) >= 0 && bcd2(d[23]) >= 0 && bcd2(d[24]) >= 0) {
		out->alt_valid = true;
		out->alt_m = (double)(bcd2(d[22]) * 1000 + bcd2(d[23]) * 10) + (double)bcd2(d[24]) / 10.0;
		if ((d[25] & 0x0f) == 1)
			out->alt_m = -out->alt_m;
	}
	// Course d[26..27] (0359), speed d[28..30] (0.1 km/h)
	if (n >= 28 && bcd2(d[26]) >= 0 && bcd2(d[27]) >= 0)
		out->course = bcd2(d[26]) * 100 + bcd2(d[27]);
	if (n >= 31 && bcd2(d[28]) >= 0 && bcd2(d[29]) >= 0 && bcd2(d[30]) >= 0)
		out->speed_tenths = bcd2(d[28]) * 10000 + bcd2(d[29]) * 100 + bcd2(d[30]);
	// Date d[31..37]: yyyy mm dd HH MM SS
	if (n >= 38) {
		int v[7];

		for (i = 0; i < 7; i++)
			v[i] = bcd2(d[31 + i]);
		if (v[0] >= 0 && v[1] >= 0 && v[2] >= 1 && v[2] <= 12 && v[3] >= 1 && v[3] <= 31 && v[4] >= 0 && v[4] <= 23 &&
				v[5] >= 0 && v[5] <= 59 && v[6] >= 0 && v[6] <= 59) {
			char t[64];	/* wide enough for any int, as the compiler sees it */

			snprintf(t, sizeof(t), "%02d%02d-%02d-%02d %02d:%02d:%02d", v[0], v[1], v[2], v[3], v[4], v[5], v[6]);
			memcpy(out->time, t, sizeof(out->time) - 1);
			out->time[sizeof(out->time) - 1] = '\0';
		}
	}
	return true;
}

void dv_locator(double lat, double lon, char out[7])
{
	double x = lon + 180.0;
	double y = lat + 90.0;
	int a;
	int b;

	if (x < 0.0)
		x = 0.0;
	if (x >= 360.0)
		x = 359.999999;
	if (y < 0.0)
		y = 0.0;
	if (y >= 180.0)
		y = 179.999999;
	a = (int)(x / 20.0);
	b = (int)(y / 10.0);
	out[0] = (char)('A' + a);
	out[1] = (char)('A' + b);
	x -= a * 20.0;
	y -= b * 10.0;
	a = (int)(x / 2.0);
	b = (int)y;
	out[2] = (char)('0' + a);
	out[3] = (char)('0' + b);
	x -= a * 2.0;
	y -= b;
	out[4] = (char)('A' + (int)(x * 12.0));
	out[5] = (char)('A' + (int)(y * 24.0));
	out[6] = '\0';
}

//
// Addition 71: own position, locator to position, distance and bearing (see dv.h)
//

bool dv_fix_parse(const uint8_t *d, size_t n, struct dv_position *out)
{
	uint8_t b[11 + 64];
	const size_t m = n < 64 ? n : 64;

	memset(b, ' ', 11);
	memcpy(b + 11, d, m);
	if (!dv_position_parse(b, 11 + m, out))
		return false;
	out->call[0] = '\0';
	out->symbol[0] = '\0';
	return true;
}

// A locator as it is written: JO22ma, JO22ma35 (2026-12-26): the fifth and sixth character
// small, letters and digits only, at most 8. out may be in
void dv_locator_text(const char *in, char *out, size_t n)
{
	size_t k = 0;

	for (size_t i = 0; in[i] != '\0' && k < 8 && k + 1 < n; i++) {
		const unsigned char ch = (unsigned char)in[i];

		if (ch < 0x80 && isalnum(ch)) {
			const int c = k == 4 || k == 5 ? tolower(ch) : toupper(ch);

			out[k++] = (char)c;
		}
	}
	if (n > 0)
		out[k] = '\0';
}

bool dv_locator_pos(const char *loc, double *lat, double *lon)
{
	const size_t n = strlen(loc);
	double w = 20.0;	/* the size of the square in longitude; latitude half of it */
	int c[8];
	size_t i;

	if (n != 4 && n != 6 && n != 8)
		return false;
	for (i = 0; i < n; i++) {
		const int ch = toupper((unsigned char)loc[i]);

		if (i % 4 < 2 && i < 2)
			c[i] = ch >= 'A' && ch <= 'R' ? ch - 'A' : -1;
		else if (i == 4 || i == 5)
			c[i] = ch >= 'A' && ch <= 'X' ? ch - 'A' : -1;
		else
			c[i] = ch >= '0' && ch <= '9' ? ch - '0' : -1;
		if (c[i] < 0)
			return false;
	}
	*lon = -180.0 + c[0] * 20.0 + c[2] * 2.0;
	*lat = -90.0 + c[1] * 10.0 + c[3] * 1.0;
	w = 2.0;
	if (n >= 6) {
		*lon += c[4] * (2.0 / 24.0);
		*lat += c[5] * (1.0 / 24.0);
		w = 2.0 / 24.0;
	}
	if (n == 8) {
		*lon += c[6] * (2.0 / 240.0);
		*lat += c[7] * (1.0 / 240.0);
		w = 2.0 / 240.0;
	}
	*lon += w / 2.0;
	*lat += w / 4.0;
	return true;
}

void dv_distance(double lat1, double lon1, double lat2, double lon2, double *km, int *bearing)
{
	const double r = 3.14159265358979323846 / 180.0;
	const double p1 = lat1 * r;
	const double p2 = lat2 * r;
	const double dl = (lon2 - lon1) * r;
	const double a = sin((p2 - p1) / 2.0) * sin((p2 - p1) / 2.0) + cos(p1) * cos(p2) * sin(dl / 2.0) * sin(dl / 2.0);
	double b = atan2(sin(dl) * cos(p2), cos(p1) * sin(p2) - sin(p1) * cos(p2) * cos(dl)) / r;

	*km = 6371.0 * 2.0 * atan2(sqrt(a), sqrt(1.0 - a));
	if (b < 0.0)
		b += 360.0;
	*bearing = (int)(b + 0.5) % 360;
}
