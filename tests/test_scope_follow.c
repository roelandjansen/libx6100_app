// SPDX-License-Identifier: GPL-3.0-or-later
//
// Host test: the scope in CENTER mode follows the VFO at once (core/scope_follow)
//

#include <stdio.h>
#include <stdlib.h>

#include "core/scope_follow.h"

static int G_FAILS;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
		G_FAILS++; \
	} \
} while (0)

// A centre-mode row: +-50 kHz around mid
static void row(struct scope_follow *f, bool centre, uint64_t mid, uint32_t t)
{
	scope_follow_row(f, centre, mid - 50000u, mid + 50000u, t);
}

int main(void)
{
	struct scope_follow f;

	// A tap: the frequency first, the rows of the new centre after
	scope_follow_reset(&f);
	scope_follow_vfo(&f, true, 14100000u, 0);
	row(&f, true, 14100000u, 10);
	row(&f, true, 14100000u, 40);
	CHECK(scope_follow_shift(&f, 50) == 0);
	scope_follow_vfo(&f, true, 14112000u, 100);
	CHECK(scope_follow_shift(&f, 110) == 12000);
	row(&f, true, 14100000u, 130);	/* still the old centre */
	CHECK(scope_follow_shift(&f, 140) == 12000);
	row(&f, true, 14112000u, 200);	/* the new one */
	CHECK(scope_follow_shift(&f, 210) == 0);

	// Two taps before the rows: the first centre leaves the second's shift
	scope_follow_vfo(&f, true, 14115000u, 300);
	scope_follow_vfo(&f, true, 14120000u, 320);
	CHECK(scope_follow_shift(&f, 330) == 8000);
	row(&f, true, 14115000u, 360);
	CHECK(scope_follow_shift(&f, 370) == 5000);
	row(&f, true, 14120000u, 400);
	CHECK(scope_follow_shift(&f, 410) == 0);

	// The rig's knob: rows first, then the frequency: no shift
	row(&f, true, 14121000u, 500);
	scope_follow_vfo(&f, true, 14121000u, 520);
	CHECK(scope_follow_shift(&f, 530) == 0);

	// ... frequency first, then rows: shifted for the moment
	scope_follow_vfo(&f, true, 14122000u, 600);
	CHECK(scope_follow_shift(&f, 610) == 1000);
	row(&f, true, 14122000u, 640);
	CHECK(scope_follow_shift(&f, 650) == 0);

	// No rows of the new centre (out of range, ...): given up after a second
	scope_follow_vfo(&f, true, 14130000u, 700);
	CHECK(scope_follow_shift(&f, 1500) == 8000);
	CHECK(scope_follow_shift(&f, 1800) == 0);
	row(&f, true, 14130000u, 1900);
	CHECK(scope_follow_shift(&f, 1910) == 0);

	// FIX mode: never shifted
	scope_follow_vfo(&f, false, 14140000u, 2000);
	CHECK(scope_follow_shift(&f, 2010) == 0);
	row(&f, false, 14150000u, 2100);
	CHECK(scope_follow_shift(&f, 2110) == 0);

	// A row past the shift (the rig went further): none left
	scope_follow_reset(&f);
	scope_follow_vfo(&f, true, 7100000u, 0);
	row(&f, true, 7100000u, 10);
	scope_follow_vfo(&f, true, 7105000u, 100);
	row(&f, true, 7110000u, 150);
	CHECK(scope_follow_shift(&f, 160) == 0);

	// The filter-centre offset (rows' centre beside the carrier) moves with it
	scope_follow_reset(&f);
	scope_follow_vfo(&f, true, 3700000u, 0);
	row(&f, true, 3701500u, 10);
	scope_follow_vfo(&f, true, 3710000u, 100);
	CHECK(scope_follow_shift(&f, 110) == 10000);
	row(&f, true, 3711500u, 150);
	CHECK(scope_follow_shift(&f, 160) == 0);

	// Another band or MAIN / SUB (wider than the view): not shifted
	scope_follow_reset(&f);
	scope_follow_vfo(&f, true, 144300000u, 0);
	row(&f, true, 144300000u, 10);
	scope_follow_vfo(&f, true, 432200000u, 100);
	CHECK(scope_follow_shift(&f, 110) == 0);
	scope_follow_vfo(&f, true, 432230000u, 200);	/* a tap there: within the view */
	CHECK(scope_follow_shift(&f, 210) == 30000);

	if (G_FAILS != 0)
		return EXIT_FAILURE;
	printf("test_scope_follow: ok\n");
	return EXIT_SUCCESS;
}
