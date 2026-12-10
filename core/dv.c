// SPDX-License-Identifier: GPL-3.0-or-later
//
// D-STAR routes (core addition 64), see dv.h. Checked against an IC-9700 trace
// (2026-12-10): local CQ UR CQCQCQ / R1 PI1UTR B / R2 blank, gateway CQ R2 PI1UTR G,
// another repeater UR /PI1ALKB, echo UR "       E"
//

#include "core/dv.h"

#include <ctype.h>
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
