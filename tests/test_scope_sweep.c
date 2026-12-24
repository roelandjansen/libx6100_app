// SPDX-License-Identifier: GPL-3.0-or-later
//
// Addition 87: a swept scope's tail not swept yet (zero bins while tuning, IC-7110 trace
// 2026-12-24) filled from the last row of the same span, moved with the low edge.
//

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/scope.h"

static int G_FAILS;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
		G_FAILS++; \
	} \
} while (0)

#define C_LEN	475

// A frequency as Icom sends it: five BCD bytes, the 1 Hz / 10 Hz byte first
static void bcd5(uint8_t *p, uint64_t hz)
{
	for (int i = 0; i < 5; i++) {
		const unsigned int two = (unsigned int)(hz % 100);

		p[i] = (uint8_t)(((two / 10) << 4) | (two % 10));
		hz /= 100;
	}
}

// One complete row in one frame (seq 01 of 01, as over the LAN): Center mode, centre and
// half span, in range, then the bins
static size_t frame(uint8_t *out, uint64_t centre, uint64_t half, const uint8_t *bins)
{
	out[0] = 0x01;
	out[1] = 0x01;
	out[2] = 0x00;
	bcd5(out + 3, centre);
	bcd5(out + 8, half);
	out[13] = 0x00;
	memcpy(out + 14, bins, C_LEN);
	return 14 + C_LEN;
}

int main(void)
{
	static struct scope_asm a;
	static struct radio_scope_row row;
	uint8_t f[14 + C_LEN];
	uint8_t full[C_LEN];
	uint8_t part[C_LEN];
	size_t n;
	int ok;

	scope_asm_reset(&a);
	for (int i = 0; i < C_LEN; i++)
		full[i] = (uint8_t)(1 + i % 150);

	// A full row at 14.000 MHz, +-50 kHz
	n = frame(f, 14000000, 50000, full);
	CHECK(scope_asm_parse(&a, f, n, 0x88, C_LEN, &row));
	CHECK(row.len == C_LEN && memcmp(row.bins, full, C_LEN) == 0);

	// Tuned 20 kHz up: swept up to bin 241, the rest zero. 20 kHz is 95 bins at 100 kHz / 475
	memset(part, 0, sizeof(part));
	memset(part, 200, 241);
	n = frame(f, 14020000, 50000, part);
	CHECK(scope_asm_parse(&a, f, n, 0x88, C_LEN, &row));
	ok = 1;
	for (int i = 0; i < 241; i++)
		ok &= row.bins[i] == 200;
	CHECK(ok);
	ok = 1;
	for (int i = 241; i < C_LEN; i++)
		ok &= row.bins[i] == (i + 95 < C_LEN ? full[i + 95] : 0);	/* the old trace, moved */
	CHECK(ok);

	// Another span: nothing to take from, the zeros stay
	n = frame(f, 14020000, 25000, part);
	CHECK(scope_asm_parse(&a, f, n, 0x88, C_LEN, &row));
	CHECK(row.bins[300] == 0 && row.bins[474] == 0 && row.bins[0] == 200);

	// The same zero tail as the last row (the X6100's widest span): stays zero
	n = frame(f, 14020000, 25000, part);
	CHECK(scope_asm_parse(&a, f, n, 0x88, C_LEN, &row));
	CHECK(row.bins[300] == 0 && row.bins[474] == 0);

	// A tail of fewer than four zeros is data: left alone
	memcpy(part, full, C_LEN);
	part[473] = 0;
	part[474] = 0;
	n = frame(f, 14020000, 25000, part);
	CHECK(scope_asm_parse(&a, f, n, 0x88, C_LEN, &row));
	CHECK(row.bins[473] == 0 && row.bins[474] == 0);

	// Addition 90: keyed, a row zero but for the TX signal in the middle (IC-7110). Every
	// zero from the last row, the signal kept; not kept as the last row
	n = frame(f, 14020000, 25000, full);
	CHECK(scope_asm_parse(&a, f, n, 0x88, C_LEN, &row));
	memset(part, 0, sizeof(part));
	memset(part + 236, 250, 3);
	a.keyed = true;
	for (int k = 0; k < 2; k++) {
		n = frame(f, 14020000, 25000, part);
		CHECK(scope_asm_parse(&a, f, n, 0x88, C_LEN, &row));
		CHECK(row.bins[0] == full[0] && row.bins[100] == full[100] && row.bins[474] == full[474]);
		CHECK(row.bins[236] == 250 && row.bins[238] == 250);
	}

	// Keyed with a real scope (few zeros): as sent
	memcpy(part, full, C_LEN);
	part[10] = 0;
	n = frame(f, 14020000, 25000, part);
	CHECK(scope_asm_parse(&a, f, n, 0x88, C_LEN, &row));
	CHECK(row.bins[10] == 0 && row.bins[11] == full[11]);
	a.keyed = false;

	if (G_FAILS != 0) {
		fprintf(stderr, "test_scope_sweep: %d failure(s)\n", G_FAILS);
		return EXIT_FAILURE;
	}
	printf("test_scope_sweep: ok\n");
	return EXIT_SUCCESS;
}
