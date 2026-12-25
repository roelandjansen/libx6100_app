// SPDX-License-Identifier: GPL-3.0-or-later
//
// wfview .rig file reader (QSettings INI format, [General] Version=2.10).
//
// Only the keys this client uses are read; unknown keys are ignored, and
// the version is informational only, both as wfview does. Only Icom rig
// files (Manufacturer=0) are used, as wfview filters by manufacturer.
//

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RIG_NAME_LEN		48
#define RIG_CMD_BYTES		8
#define RIG_MAX_CMDS		256
#define RIG_MAX_MEMFIELDS	48	/* 2026-12-22: 32 dropped the IC-705 / 7110 name (their 34th field) */
#define RIG_MEMFMT_MAX	255	/* largest position and length in MemFormat; a CI-V memory frame is shorter */
#define RIG_MAX_EDGE_RANGES	16
#define RIG_MAX_PERIODIC	96
#define RIG_MAX_MODES		32
#define RIG_MAX_FILTERS		16
#define RIG_MAX_SPANS		24
#define RIG_MAX_SCOPEMODES	8
#define RIG_MAX_METERS		128
#define RIG_MAX_INPUTS		16
#define RIG_MAX_BANDS		48
#define RIG_MAX_SIMPLE		16

struct rig_cmd {
	char type[RIG_NAME_LEN];
	uint8_t bytes[RIG_CMD_BYTES];
	size_t n;
	int min;
	int max;
	int nbytes;
	bool cmd29;
	bool get;
	bool set;
	bool admin;
};

struct rig_periodic {
	char command[RIG_NAME_LEN];
	char priority[16];
	int vfo;
};

struct rig_mode {
	int num;
	int reg;
	int min;
	int max;
	char name[RIG_NAME_LEN];
};

struct rig_filter {
	int num;
	int modes;
	char name[RIG_NAME_LEN];
};

struct rig_memfield {
	char spec;		/* wfview's letter: b channel, f frequency, g mode, z name, ... */
	int pos;
	int len;
};

struct rig_span {
	int num;
	uint32_t freq;
	char name[RIG_NAME_LEN];
};

struct rig_named {
	int num;
	int reg;
	char name[RIG_NAME_LEN];
};

struct rig_meter {
	char meter[RIG_NAME_LEN];
	int rig_val;
	double actual;
	bool red_line;
};

struct rig_band {
	int num;
	int bsr;
	uint64_t start;
	uint64_t end;
	int bytes;
	double power;		/* the band's full TX power in W (Power; 0 none, 0.5 on the IC-905's 10 GHz), 2026-11-27 */
	double range_mhz;	/* addition 20: the top of its scope fixed edge range (Range; 0 none) */
	int group;		/* addition 45: MAIN and SUB never in one group (Group; 0 none: unrestricted) */
	char region[16];
	char name[RIG_NAME_LEN];
};

struct rig_def {

	//
	// [Rig] scalars
	//
	char version[16];
	int manufacturer;
	char model[RIG_NAME_LEN];
	int civ_address;
	int receivers;
	int vfos;
	int spect_seq_max;
	int spect_amp_max;
	int spect_len_max;
	bool has_spectrum;
	bool has_transmit;
	bool has_fd_comms;
	bool has_command29;

	//
	// Memories (addition 18): channels MemStart .. MemStart + Memories - 1, and the
	// layout of a Memory Contents answer (MemFormat: %pos.len spec, pos 1-based)
	//
	int memories;
	int mem_start;
	int mem_groups;
	uint64_t att_max_hz;	/* AttenuatorMaxHz (2026-12-08): the attenuator works up to here, 0 everywhere
				   (IC-705: 74.799999 MHz, none on 2 m / 70 cm) */
	size_t n_memfmt;
	struct rig_memfield memfmt[RIG_MAX_MEMFIELDS];

	//
	// Addition 81 (2026-12-19): other attenuator and preamp steps above VUHFFromHz, as
	// Num lists of the Attenuators / Preamps entries (VUHFAttenuators=0,10; VUHFPreamps=0,1).
	// IC-7110: 20 dB up to 74.8 MHz, 10 dB above; P.AMP 2 on HF / 50 MHz only (IC-705
	// too): a step the rig refuses there stuck the key (OFF never came back)
	//
	uint64_t vuhf_hz;
	size_t n_vuhf_att;
	int vuhf_att[RIG_MAX_SIMPLE];
	size_t n_vuhf_pre;
	int vuhf_pre[RIG_MAX_SIMPLE];
	size_t n_hf_att;		/* below VUHFFromHz: HFAttenuators=0,20 (IC-7110), HFPreamps */
	int hf_att[RIG_MAX_SIMPLE];
	size_t n_hf_pre;
	int hf_pre[RIG_MAX_SIMPLE];

	//
	// Arrays
	//
	size_t n_cmds;
	struct rig_cmd cmds[RIG_MAX_CMDS];
	size_t n_periodic;
	struct rig_periodic periodic[RIG_MAX_PERIODIC];
	size_t n_modes;
	struct rig_mode modes[RIG_MAX_MODES];
	size_t n_filters;
	struct rig_filter filters[RIG_MAX_FILTERS];
	size_t n_spans;
	struct rig_span spans[RIG_MAX_SPANS];
	size_t n_scope_modes;
	struct rig_named scope_modes[RIG_MAX_SCOPEMODES];
	size_t n_meters;
	struct rig_meter meters[RIG_MAX_METERS];
	size_t n_inputs;
	struct rig_named inputs[RIG_MAX_INPUTS];
	size_t n_attenuators;
	struct rig_named attenuators[RIG_MAX_SIMPLE];
	size_t n_preamps;
	struct rig_named preamps[RIG_MAX_SIMPLE];
	size_t n_bands;
	struct rig_band bands[RIG_MAX_BANDS];

	//
	// Scope fixed edge ranges (addition 20), from the bands' Range: range n (1-based) runs
	// from the top of n - 1 (30 kHz for the first) to edge_top_hz[n - 1]
	//
	size_t n_edge_ranges;
	uint64_t edge_top_hz[RIG_MAX_EDGE_RANGES];

	char path[512];
};

//
// Loading
//

int rigfile_load(struct rig_def *r, const char *path, char *err, size_t err_size);
int rigfile_find(struct rig_def *r, const char *dir, int civ_address, char *err, size_t err_size);

// The scope fixed edge range (1-based) a frequency is in, 0 none; its low and high
// end (addition 20)
int rigfile_edge_range(const struct rig_def *r, uint64_t hz);
bool rigfile_edge_range_hz(const struct rig_def *r, int range, uint64_t *low, uint64_t *high);

// Addition 45: the band group a frequency is in (the Group of a band holding it; 0 none,
// unrestricted), and the span of the band it is in (every entry of that band name, the
// regions together) for tuning that wraps within the band as the IC-9700 does
int rigfile_band_group(const struct rig_def *r, uint64_t hz);
bool rigfile_band_span(const struct rig_def *r, uint64_t hz, uint64_t *low, uint64_t *high);

//
// Lookup
//

const struct rig_cmd *rigfile_cmd(const struct rig_def *r, const char *type);

// Addition 81: the attenuator / preamp steps the rig takes at hz (0: not known, all of
// them), OFF first, copied into out (RIG_MAX_SIMPLE entries); their number, 0 for none
// there (AttenuatorMaxHz)
size_t rigfile_attenuators_at(const struct rig_def *r, uint64_t hz, struct rig_named *out);
size_t rigfile_preamps_at(const struct rig_def *r, uint64_t hz, struct rig_named *out);
