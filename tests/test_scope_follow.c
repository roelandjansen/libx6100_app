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
	uint32_t t;

	// A tap: the frequency first, the rows of the new centre after
	scope_follow_reset(&f);
	scope_follow_vfo(&f, true, 14100000u, 0);
	row(&f, true, 14100000u, 10);
	CHECK(scope_follow_shift(&f, 50) == 0);
	scope_follow_vfo(&f, true, 14112000u, 1000);
	CHECK(scope_follow_shift(&f, 1010) == 12000);
	row(&f, true, 14100000u, 1030);	/* still the old centre */
	CHECK(scope_follow_shift(&f, 1040) == 12000);
	row(&f, true, 14112000u, 1100);	/* the new one */
	CHECK(scope_follow_shift(&f, 1110) == 0);
	CHECK(scope_follow_shift(&f, 2000) == 0);

	// The rig's knob, rows first: drawn against the VFO shown until it comes
	row(&f, true, 14113000u, 3000);
	CHECK(scope_follow_shift(&f, 3005) == -1000);
	scope_follow_vfo(&f, true, 14113000u, 3010);
	CHECK(scope_follow_shift(&f, 3020) == 0);
	CHECK(scope_follow_shift(&f, 4000) == 0);

	// A drag: steps and rows interleaved in any order, never off the VFO
	for (t = 5000; t < 6000; t += 20) {
		const uint64_t v = 14113000u + (t - 5000) / 20 * 100u;

		if ((t / 20) % 3 == 0) {
			row(&f, true, v > 14113300u ? v - 300u : 14113000u, t);	/* rows lag */
			scope_follow_vfo(&f, true, v, t + 1);
		} else {
			scope_follow_vfo(&f, true, v, t);
			row(&f, true, v > 14113200u ? v - 200u : 14113000u, t + 1);
		}
		CHECK(scope_follow_shift(&f, t + 2) >= 0 && scope_follow_shift(&f, t + 2) <= 300);
	}
	scope_follow_vfo(&f, true, 14118000u, 6000);
	row(&f, true, 14118000u, 6100);
	CHECK(scope_follow_shift(&f, 6110) == 0);
	CHECK(scope_follow_shift(&f, 7000) == 0);

	// No rows of the new centre (scope hold, ...): kept by frequency
	scope_follow_vfo(&f, true, 14126000u, 8000);
	CHECK(scope_follow_shift(&f, 9500) == 8000);
	row(&f, true, 14126000u, 9600);
	CHECK(scope_follow_shift(&f, 9610) == 0);

	// FIX mode: never shifted
	scope_follow_vfo(&f, false, 14140000u, 10000);
	CHECK(scope_follow_shift(&f, 10010) == 0);
	row(&f, false, 14150000u, 10100);
	CHECK(scope_follow_shift(&f, 10110) == 0);

	// Filter centre: the rows' centre beside the carrier, kept
	scope_follow_reset(&f);
	scope_follow_vfo(&f, true, 3700000u, 0);
	row(&f, true, 3701500u, 10);
	scope_follow_vfo(&f, true, 3710000u, 1000);
	CHECK(scope_follow_shift(&f, 1010) == 10000);
	row(&f, true, 3711500u, 1050);
	CHECK(scope_follow_shift(&f, 1060) == 0);
	// ... another mode, the offset changes (rows move, VFO stays): taken again
	row(&f, true, 3708500u, 2000);
	CHECK(scope_follow_shift(&f, 2010) == 3000);
	CHECK(scope_follow_shift(&f, 2600) == 0);

	// Another band or MAIN / SUB (wider than the view): not shifted
	scope_follow_reset(&f);
	scope_follow_vfo(&f, true, 144300000u, 0);
	row(&f, true, 144300000u, 10);
	scope_follow_vfo(&f, true, 432200000u, 1000);
	CHECK(scope_follow_shift(&f, 1010) == 0);
	row(&f, true, 432200000u, 1100);
	CHECK(scope_follow_shift(&f, 1110) == 0);
	scope_follow_vfo(&f, true, 432230000u, 2000);	/* a tap there: within the view */
	CHECK(scope_follow_shift(&f, 2010) == 30000);

	if (G_FAILS != 0)
		return EXIT_FAILURE;
	printf("test_scope_follow: ok\n");
	return EXIT_SUCCESS;
}
