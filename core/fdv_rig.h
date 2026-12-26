// SPDX-License-Identifier: GPL-3.0-or-later
//
// The rig set for RADE V2 (core addition 95, 2026-12-26). V2 is about 830 Hz wide around
// 1500 Hz (1110-1940 Hz), so USB-D with a 1.2 kHz filter loses none of it and keeps strong
// neighbours off the AGC. With the option on, RECEIVE pressed with V2 sets the receiver RADE
// listens on to USB-D with FIL2, and the 1.2 kHz roofing filter where the rig has one
// (IC-785x); RECEIVE off, V1, the other receiver or a disconnect puts mode, filter and
// roofing back.
//
// - Only a press does it (fdv_rig_press): RECEIVE restored at a connect leaves the rig alone.
// - The width of FIL2 is read, never changed: fdv_rig_text() warns when it does not fit.
// - Another band (2026-12-26): USB-D there too, whatever mode the band comes up in, but FM, AM
//   and DV are left alone. RECEIVE off puts back the band then on; a band left in USB-D gets
//   its own mode back when it is next selected, on the frequency it was left on.
// - A mode chosen by hand on the same band stays; nothing but the roofing filter is put back.
// - A lost link: put back once the same rig (fdv_rig_set_key) is connected again.
// - Not from DV: leaving it leaves the repeater (DR) too, which could not be put back.
//
// The host's main thread only.
//

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/fdv.h"
#include "core/rigfile.h"
#include "model/radio_state.h"

#define FDV_RIG_FILTER		2	// FIL2
#define FDV_RIG_MIN_HZ		1000	// narrower loses signal: 900 Hz 0.3 dB, 800 Hz 1.2 dB
#define FDV_RIG_MAX_HZ		1500	// wider is no 1.2 kHz filter
#define FDV_RIG_ROOFING_1K2	3	// Roofing Filter: 0 15 kHz, 1 6 kHz, 2 3 kHz, 3 1.2 kHz

//
// What the host provides: slot is the receiver as radio_state.rx[] has it; at_end: a
// disconnect follows (session_at_end_mode / session_at_end_value)
//

struct fdv_rig_host {
	int (*set_mode)(int slot, int mode_num, int data, int filter, bool at_end);
	int (*set_value)(int slot, const char *type, int value, bool at_end);
	void (*log)(const char *msg);		// or NULL
};

//
// One pass: the rig as it is
//

struct fdv_rig_in {
	bool up;				// connected
	const struct radio_state *st;
	const struct rig_def *def;		// NULL: not known yet
	int slot[2];				// MAIN, SUB: the index in st->rx[]
	const struct fdv_status *fdv;
	int64_t now_ms;
};

void fdv_rig_init(const struct fdv_rig_host *host);	// the struct is copied
void fdv_rig_set_key(const char *key);			// which rig is (to be) connected
void fdv_rig_enable(bool on);				// the option; off puts the rig back
bool fdv_rig_enabled(void);
void fdv_rig_press(void);				// RECEIVE, V1 / V2, MAIN / SUB or the option by hand
void fdv_rig_pass(const struct fdv_rig_in *in);
void fdv_rig_end(void);					// before a disconnect

// "USB-D FIL2 1200 Hz, roofing 1.2 kHz" while the rig is set, "" else; true for a warning
// (the filter too narrow or too wide, USB-D not taken), which is the text then
bool fdv_rig_text(char *out, size_t n);
