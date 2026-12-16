// SPDX-License-Identifier: GPL-3.0-or-later
//
// D-STAR access repeaters. See dv_access.h.
//

#include "core/dv_access.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "model/radio_state.h"

bool dv_access_main_selected(const struct radio_state *st)
{
	return st->receivers < 2 || st->rx_absolute || !st->rx_selected.valid || st->rx_selected.value != 1;
}

bool dv_access_from(const struct radio_state *st, struct dv_access *out)
{
	const struct radio_rx *m = &st->rx[0];
	char gw[DV_FIELD + 1];
	int dup;

	memset(out, 0, sizeof(*out));
	if (!dv_access_main_selected(st))
		return false;
	if (!m->mode[0].valid || strcmp(m->mode[0].name, "DV") != 0 || !m->freq_valid[0] || m->freq_hz[0] == 0)
		return false;
	if (!st->dv.tx_valid || !dv_gateway_of(st->dv.r1, gw))
		return false;
	if (!st->tx_split.valid || (st->tx_split.value != 0x11 && st->tx_split.value != 0x12))
		return false;
	dup = st->tx_split.value - 0x10;
	if (!st->tx_dup_offset.valid || st->tx_dup_offset.value <= 0)
		return false;
	snprintf(out->rpt, sizeof(out->rpt), "%s", st->dv.r1);
	out->freq_hz = m->freq_hz[0];
	out->duplex = dup;
	out->offset_hz = (uint32_t)st->tx_dup_offset.value;
	return true;
}

bool dv_access_add(struct dv_access_book *b, const struct dv_access *a)
{
	int at = -1;

	if (a->rpt[0] == '\0' || a->rpt[0] == ' ' || a->freq_hz == 0)
		return false;
	for (int i = 0; i < b->n; i++)
		if (strcmp(b->e[i].rpt, a->rpt) == 0)
			at = i;
	if (at == 0 && b->e[0].freq_hz == a->freq_hz && b->e[0].duplex == a->duplex &&
			b->e[0].offset_hz == a->offset_hz)
		return false;
	if (at < 0)
		at = b->n < DV_ACCESS_N ? b->n++ : DV_ACCESS_N - 1;
	memmove(&b->e[1], &b->e[0], (size_t)at * sizeof(b->e[0]));
	b->e[0] = *a;
	return true;
}

void dv_access_text(const struct dv_access *a, char *out, size_t size)
{
	char rpt[DV_FIELD + 1];
	size_t n;

	snprintf(rpt, sizeof(rpt), "%s", a->rpt);
	for (n = strlen(rpt); n > 0 && rpt[n - 1] == ' '; n--)
		rpt[n - 1] = '\0';
	snprintf(out, size, "%s  %" PRIu64 ".%04" PRIu64 " %c%u.%u", rpt, a->freq_hz / 1000000,
		(a->freq_hz % 1000000) / 100, a->duplex == 2 ? '+' : '-', (unsigned int)(a->offset_hz / 1000000),
		(unsigned int)((a->offset_hz % 1000000) / 100000));
}

void dv_access_format(const struct dv_access_book *b, char *out, size_t size)
{
	size_t k = 0;

	if (size == 0)
		return;
	out[0] = '\0';
	for (int i = 0; i < b->n; i++) {
		const int w = snprintf(out + k, size - k, "%s%s:%" PRIu64 ":%c:%u", i > 0 ? "," : "", b->e[i].rpt,
			b->e[i].freq_hz, b->e[i].duplex == 2 ? '+' : '-', (unsigned int)b->e[i].offset_hz);

		if (w < 0 || (size_t)w >= size - k) {	/* no room: the entries so far */
			out[k] = '\0';
			return;
		}
		k += (size_t)w;
	}
}

void dv_access_parse(struct dv_access_book *b, const char *text)
{
	const char *p = text;

	memset(b, 0, sizeof(*b));
	while (*p != '\0' && b->n < DV_ACCESS_N) {
		const char *end = strchr(p, ',');
		const size_t len = end != NULL ? (size_t)(end - p) : strlen(p);
		char item[64];
		char *c1;
		char *c2;
		char *c3;

		if (len < sizeof(item)) {
			memcpy(item, p, len);
			item[len] = '\0';
			c1 = strchr(item, ':');
			c2 = c1 != NULL ? strchr(c1 + 1, ':') : NULL;
			c3 = c2 != NULL ? strchr(c2 + 1, ':') : NULL;
			if (c3 != NULL && (size_t)(c1 - item) <= DV_FIELD) {
				struct dv_access a;

				memset(&a, 0, sizeof(a));
				*c1 = '\0';
				dv_field(a.rpt, item);
				a.freq_hz = strtoull(c1 + 1, NULL, 10);
				a.duplex = c2[1] == '+' ? 2 : 1;
				a.offset_hz = (uint32_t)strtoul(c3 + 1, NULL, 10);
				if (a.freq_hz != 0 && a.offset_hz != 0 && a.rpt[0] != ' ')
					b->e[b->n++] = a;
			}
		}
		if (end == NULL)
			break;
		p = end + 1;
	}
}
