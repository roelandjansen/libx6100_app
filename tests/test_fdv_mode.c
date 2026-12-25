// SPDX-License-Identifier: GPL-3.0-or-later
//
// fdv_mode_warning (2026-12-25): the rig's mode for RADE. USB always fine, LSB for V1
// only (older V1 stations used LSB on 40, 80 and 160 m), anything else never.
//

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/fdv.h"

static int G_FAILS;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
		G_FAILS++; \
	} \
} while (0)

int main(void)
{
	char t[48];

	CHECK(!fdv_mode_warning(true, "USB", t, sizeof(t)) && t[0] == '\0');
	CHECK(!fdv_mode_warning(true, "USB-D", t, sizeof(t)));
	CHECK(!fdv_mode_warning(false, "USB", t, sizeof(t)));
	CHECK(!fdv_mode_warning(false, "LSB", t, sizeof(t)));	/* V1 on LSB: allowed */
	CHECK(!fdv_mode_warning(false, "LSB-D", t, sizeof(t)));
	CHECK(fdv_mode_warning(true, "LSB", t, sizeof(t)) && strcmp(t, "LSB: RADE V2 is USB") == 0);
	CHECK(fdv_mode_warning(true, "LSB-D", t, sizeof(t)) && strcmp(t, "LSB-D: RADE V2 is USB") == 0);
	CHECK(fdv_mode_warning(true, "AM", t, sizeof(t)) && strcmp(t, "AM: RADE needs USB") == 0);
	CHECK(fdv_mode_warning(false, "FM", t, sizeof(t)) && strcmp(t, "FM: RADE needs USB") == 0);
	CHECK(!fdv_mode_warning(true, NULL, t, sizeof(t)));	/* not known yet: quiet */
	CHECK(!fdv_mode_warning(true, "", t, sizeof(t)));

	if (G_FAILS != 0) {
		fprintf(stderr, "test_fdv_mode: %d failure(s)\n", G_FAILS);
		return EXIT_FAILURE;
	}
	printf("test_fdv_mode: ok\n");
	return EXIT_SUCCESS;
}
