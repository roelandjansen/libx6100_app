// SPDX-License-Identifier: GPL-3.0-or-later
//
// Radio state as decoded from CI-V. Written on the network thread, read by
// the UI as a snapshot (session_get_state). A field the rig file does not
// define stays invalid; the UI hides it.
//

#pragma once

#include <stdbool.h>
#include <stdint.h>

#define RADIO_MAX_RX		2
#define RADIO_SCOPE_MAX_BINS	1024
#define RADIO_NAME_LEN		48

//
// Change groups for notification
//

#define RADIO_CHG_FREQ		0x0001u
#define RADIO_CHG_MODE		0x0002u
#define RADIO_CHG_METER		0x0004u
#define RADIO_CHG_SCOPE		0x0008u
#define RADIO_CHG_LEVELS	0x0010u
#define RADIO_CHG_FLAGS		0x0020u
#define RADIO_CHG_SCOPE_CFG	0x0040u
#define RADIO_CHG_RIG		0x0080u

enum radio_meter {
	RADIO_METER_S,
	RADIO_METER_CENTER,
	RADIO_METER_POWER,
	RADIO_METER_SWR,
	RADIO_METER_ALC,
	RADIO_METER_COMP,
	RADIO_METER_VD,
	RADIO_METER_ID,
	RADIO_METER_COUNT
};

//
// Addition 69: the DV RX status bits (20 02), as Icom's CI-V reference has them
//

#define RADIO_DV_RX_VOICE	0x40	/* receiving a digital voice call (whatever DSQL / CSQL) */
#define RADIO_DV_RX_LAST_MINE	0x20	/* the last call was finished by this station */
#define RADIO_DV_RX_SIGNAL	0x10	/* receiving a signal (the audio can be heard) */
#define RADIO_DV_RX_BK		0x08	/* receiving a BK call */
#define RADIO_DV_RX_EMR		0x04	/* receiving an EMR call */
#define RADIO_DV_RX_OTHER	0x02	/* a signal other than DV (DV and FM blink) */
#define RADIO_DV_RX_LOSS	0x01	/* packet loss shown */

struct radio_value {
	bool valid;
	int value;
};

struct radio_meter_value {
	bool valid;
	int raw;
	double cal;
	bool red;
};

struct radio_mode {
	bool valid;
	int reg;
	int num;
	int data;
	int filter;
	char name[RADIO_NAME_LEN];
	char filter_name[RADIO_NAME_LEN];
};

struct radio_scope_cfg {
	struct radio_value mode;
	struct radio_value span_hz;
	struct radio_value edge;
	struct radio_value hold;
	struct radio_value speed;
	struct radio_value ref;		/* tenths of a dB: -125 = -12.5 dB */
	struct radio_value vbw;		/* 0 narrow, 1 wide */
	struct radio_value rbw;		/* 0 wide, 1 mid, 2 narrow */
	struct radio_value center_type;	/* 0 filter centre, 1 carrier point centre, 2 carrier point centre (abs. freq.) */
};

struct radio_scope_row {
	bool valid;
	uint32_t seq;
	int64_t time_ms;
	uint64_t low_hz;
	uint64_t high_hz;
	bool oor;
	uint16_t len;
	uint8_t bins[RADIO_SCOPE_MAX_BINS];
};

struct radio_rx {

	//
	// VFOs: [0] selected / A, [1] unselected / B
	//
	bool freq_valid[2];
	uint64_t freq_hz[2];
	struct radio_mode mode[2];

	//
	// Scope configuration
	//
	struct radio_scope_cfg scope;

	//
	// Meter and receiver values of this receiver (addition 13). A Command29 rig
	// (785x, 7610, 7760) answers these with the receiver byte; the single fields in
	// radio_state hold whichever receiver answered last. A one-receiver rig, or a
	// command the rig file does not mark Command29, fills rx[0]
	//
	struct radio_meter_value s_meter;
	struct radio_value af_gain;
	struct radio_value rf_gain;
	struct radio_value squelch;
	struct radio_value nr_level;
	struct radio_value nb_level;
	struct radio_value pbt_inner;
	struct radio_value pbt_outer;
	struct radio_value filter_width;
	struct radio_value filter_shape;	/* 0 sharp, 1 soft */
	struct radio_value roofing;	/* Roofing Filter (addition 95): IC-785x 0 15 kHz, 1 6 kHz, 2 3 kHz, 3 1.2 kHz */
	struct radio_value agc;
	struct radio_value preamp;
	struct radio_value attenuator;	/* dB */
	struct radio_value antenna;	/* 0 ANT1, 1 ANT2 */
	struct radio_value antenna_rx;	/* RX-ANT of that antenna (Antenna command, second byte) */
	struct radio_value rx_antenna;	/* RX Antenna command */
	struct radio_value noise_blanker;
	struct radio_value noise_reduction;
	struct radio_value auto_notch;
	struct radio_value manual_notch;
	struct radio_value notch_pos;	/* Notch Filter: 0-255 */
	struct radio_value apf;		/* Audio Peak Filter: 0 off, else the rig's APF setting */
	struct radio_value apf_level;	/* APF Type Level: 0-255 */
	struct radio_value twin_peak;
	struct radio_value digisel;
	struct radio_value digisel_shift;	/* 0-255 */
	struct radio_value vsc;		/* VSC Status (addition 40): voice squelch control, 0 off, 1 on */
	struct radio_value ip_plus;
	struct radio_value af_mute;
	struct radio_value sql_open;	/* Various Squelch: 1 the squelch is open */
	struct radio_value tone;	/* Repeater Tone: 1 on (addition 22) */
	struct radio_value tsql;	/* Repeater TSQL: 1 on (addition 22) */
	struct radio_value tone_freq;	/* Tone Frequency: tenths of a Hz, 885 = 88.5 Hz (addition 22) */
	struct radio_value tsql_freq;	/* TSQL Frequency: tenths of a Hz (addition 23) */
	struct radio_value tone_type;	/* Tone Squelch Type: 0 off, 1 TONE, 2 TSQL, 3 DTCS, ... (addition 29) */
	struct radio_value dtcs;	/* DTCS Code/Polarity: polarity * 1000 + code, 0-3 (TX, RX reverse) (addition 29) */
};

//
// One memory channel as read from the rig (addition 18): Memory Contents parsed
// with the rig file's MemFormat
//

#define RADIO_MEM_NAME_LEN	17	/* 16 characters (IC-705 / 7110 / 9700; 2026-12-22: was 10, the rest cut off) */
#define RADIO_MEM_RAW		128	/* addition 68: a channel as the rig answered it (IC-705: 115 bytes) */

struct radio_memory {
	bool valid;		/* read from the rig */
	bool empty;		/* the channel holds nothing */
	int channel;
	uint64_t freq_hz;
	int mode_reg;
	int filter;
	int data;
	char name[RADIO_MEM_NAME_LEN];
	char ur[9];		/* 2026-12-12: the D-STAR call signs held (MemFormat t u v; IC-9700 / 705 / 905) */
	char r1[9];
	char r2[9];
	int tone_type;		/* 2026-12-22 (addition 84): 0 off, 1 TONE, 2 TSQL, 3 DTCS, ... (MemFormat j / k low); -1 not in the record */
	int tone_tenths;	/* repeater tone (n), 0.1 Hz: 885 = 88.5 Hz; 0 not in the record */
	int tsql_tenths;	/* tone squelch (o), 0.1 Hz */
	int duplex;		/* 0 simplex, 1 DUP-, 2 DUP+ (j high); -1 not in the record */
	uint8_t raw[RADIO_MEM_RAW];	/* addition 68: the answer after 1A 00, group and channel first */
	uint8_t raw_len;
};

//
// Addition 84 (2026-12-22): a memory channel edited in place (rig_write_memory_edit): the
// fields given are set, the rest of the channel stays as the rig holds it. An empty
// channel is made from scratch. A field left unchanged: freq_hz 0, the ints -1, set_name
// false. Plain data, so it can be copied as is (the session's command queue)
//

struct radio_mem_edit {
	uint64_t freq_hz;	/* Hz */
	int mode_reg;		/* the rig file's mode register (Modes Reg) */
	int filter;		/* 1-3 */
	int data;		/* 0 off, 1-3 data mode */
	int tone_type;		/* 0 off, 1 TONE, 2 TSQL, 3 DTCS, ... as the rig's record */
	int tone_tenths;	/* repeater tone, 0.1 Hz (670-2541) */
	int tsql_tenths;	/* tone squelch, 0.1 Hz */
	bool set_name;
	char name[RADIO_MEM_NAME_LEN];
};

//
// One scope fixed edge as read from the rig (addition 20): range (1-based, the rig
// file's edge ranges) and edge (1-4)
//

struct radio_scope_edge {
	bool valid;
	uint64_t low_hz;
	uint64_t high_hz;
};

//
// A band stacking register as read from the rig (addition 39): the band's code (the rig
// file's BSR), the register (1 the latest) and what it holds
//

struct radio_band_stack {
	bool valid;
	int bsr;
	int reg;
	uint64_t freq_hz;
	int mode_reg;		/* the CI-V mode code (as radio_mode.reg) */
	int mode_num;		/* the rig file's mode Num, -1 when the file has no such mode */
	int filter;		/* FIL1-3 */
	int data;		/* 0 off, 1-3 D1-D3 */

	//
	// Addition 61: tone and duplex as the register holds them (the rig file's MemFormat from
	// the frequency on: HF rigs tone mode, tone and TSQL; IC-9700 / 705 / 905 also duplex
	// and its offset)
	//
	bool tone_valid;
	int tone_mode;		/* 0 off, 1 TONE, 2 TSQL, 3 DTCS, 6-9 combinations (as 16 5D) */
	int tone_tenths;	/* the repeater tone, 885 = 88.5 Hz; 0 not held */
	int tsql_tenths;
	bool dup_valid;
	int duplex;		/* 0 simplex, 1 DUP-, 2 DUP+ */
	uint32_t offset_hz;	/* 0 not held */
};

struct radio_state {

	//
	// Rig identity
	//
	bool rig_valid;
	int model_id;
	char model[RADIO_NAME_LEN];
	int receivers;
	bool rx_absolute;	// addition 34: rx[0] / rx[1] are MAIN / SUB (Command29 rigs: 25 / 26 and the
				// receiver byte name the receiver); else the selected / the other one
	struct radio_value sat_mode;	// addition 48: Satellite Mode (16 5A), 0 off, 1 on; switched off at once for now
	struct radio_value mem_group;	// addition 60: the memory group the channels are read from (MemGroups rigs)

	//
	// Addition 63: D-STAR call signs and message as the rig holds them (IC-9700 / 705 / 905,
	// 1F 00-02, read only): MY call and its note, UR / R1 / R2 to transmit with, the TX
	// message; text as sent, spaces kept, other bytes shown as dots
	//
	struct {
		bool my_valid;
		char my[9];
		char my_note[5];
		bool tx_valid;
		char ur[9];
		char r1[9];
		char r2[9];
		bool msg_valid;
		char msg[21];

		//
		// Addition 69: what is received in DV (20 00-02 read with 02, while in DV): the
		// caller and its note, the UR / R1 / R2 it sent, its message, the RX status byte;
		// rx_seq counts new callers. The layout is checked against a trace (rx_raw)
		//
		bool rx_valid;
		char rx_call[9];
		char rx_note[5];
		char rx_ur[9];
		char rx_r1[9];
		char rx_r2[9];
		int rx_flags;		/* the two bytes before the call signs (IC-9700: 0000, 0001 an INFO answer), -1 none */
		bool rx_msg_valid;
		char rx_msg[21];
		struct radio_value rx_status;	/* RADIO_DV_RX_* bits (20 02) */
		uint32_t rx_seq;
		bool rx_seen;		/* 2026-12-12: the caller was received while connected (a new one, or voice / signal);
					   false: the first read found it from before the connect, its age unknown */
		int64_t rx_heard_ms;	/* when the caller was last read (the core's clock) */
		uint8_t rx_raw[48];	/* the last call sign answer after 20 00, as received */
		uint8_t rx_raw_len;

		//
		// Addition 70: the GPS / D-PRS position a caller sends (20 03 read with 02 00) and its
		// GPS message (20 04 read with 02), while in DV; degrees north / east positive
		//
		bool gps_valid;
		char gps_call[10];	/* call sign / SSID (9) */
		char gps_symbol[3];	/* the D-PRS symbol (2) */
		double gps_lat;
		double gps_lon;
		bool gps_alt_valid;
		double gps_alt_m;
		int gps_course;		/* degrees, -1 none */
		int gps_speed_tenths;	/* 0.1 km/h, -1 none */
		char gps_time[20];	/* "2026-12-11 21:59:51" UTC, "" none */
		char gps_locator[7];	/* Maidenhead, 6 characters */
		bool gps_msg_valid;
		char gps_msg_call[10];
		char gps_msg[44];	/* up to 43 characters */

		// Addition 71: the rig's own position (23 00, GPS Position: its GPS, or the manual
		// position), for the distance and bearing to a caller's
		bool my_pos_valid;
		double my_lat;
		double my_lon;
		char my_locator[7];
	} dv;
	struct radio_value refusing;	// addition 59: the rig refuses (FA) reads it always answers: 1 some (an IC-9700
					// in DV terminal mode?), 2 every command (DV access point mode?); 0 none
	bool sub_off;		// addition 45: SUB not in use (an IC-9700 with dual watch off: MAIN alone, SUB
				// cannot be selected); clients show it off
	int amp_max;

	//
	// Per receiver
	//
	struct radio_rx rx[RADIO_MAX_RX];

	//
	// Meters
	//
	struct radio_meter_value meter[RADIO_METER_COUNT];

	//
	// Levels and switches (BCD / bool values as wfview delivers them)
	//
	struct radio_value af_gain;
	struct radio_value rf_gain;
	struct radio_value squelch;
	struct radio_value rf_power;
	struct radio_value mic_gain;
	struct radio_value nr_level;
	struct radio_value nb_level;
	struct radio_value pbt_inner;
	struct radio_value pbt_outer;
	struct radio_value cw_pitch;
	struct radio_value key_speed;
	struct radio_value monitor_gain;
	struct radio_value agc;
	struct radio_value agc_rx[RADIO_MAX_RX];	/* per receiver: Command29 rigs (785x, 7610, 7760) answer with the receiver byte (2026-11-22) */
	struct radio_value preamp;
	struct radio_value attenuator;
	struct radio_value tuning_step;
	struct radio_value tuner;
	struct radio_value dual_watch;	// VFO Dual Watch: 0 off, 1 on (two receivers)
	struct radio_value rx_selected;	// VFO Main/Sub Band: 0 main, 1 sub is the selected (active) receiver
	struct radio_value scope_rx;	// Scope Main/Sub: 0 main, 1 sub on the (single) scope
	struct radio_value scope_dual;	// Scope Single/Dual: 0 one scope, 1 both receivers (addition 10)
	struct radio_value scope_on;	// Scope On/Off
	struct radio_value scope_output;	// Scope Data Output: the rig sends Scope Wave Data
	struct radio_value split;	/* Split/Duplex, the raw byte: 00 off, 01 split, 10 simplex, 11 DUP-, 12 DUP+ */
	struct radio_value dup_offset;	/* Read Freq Offset (addition 44): the duplex offset in Hz */
	/* Addition 46: the TX band's duplex and offset. The IC-9700 transmits on MAIN with
	 * MAIN's duplex whichever band is selected; 0F / 0C answer for the selected band, so
	 * these follow split / dup_offset only while MAIN is selected. Other rigs: the same */
	struct radio_value tx_split;
	struct radio_value tx_dup_offset;
	struct radio_value transmit;
	struct radio_value noise_blanker;
	struct radio_value noise_reduction;
	struct radio_value auto_notch;
	struct radio_value compressor;
	struct radio_value monitor;
	struct radio_value vox;
	struct radio_value break_in;
	struct radio_value dial_lock;
	struct radio_value overflow;
	struct radio_value filter_width;

	//
	// Addition 13: decoded (and so settable) since 2026-11-28; the per-receiver
	// ones are in rx[] as well
	//
	struct radio_value filter_shape;
	struct radio_value roofing;
	struct radio_value antenna;
	struct radio_value antenna_rx;
	struct radio_value rx_antenna;
	struct radio_value manual_notch;
	struct radio_value notch_pos;
	struct radio_value apf;
	struct radio_value apf_level;
	struct radio_value twin_peak;
	struct radio_value digisel;
	struct radio_value digisel_shift;
	struct radio_value vsc;
	struct radio_value ip_plus;
	struct radio_value af_mute;
	struct radio_value sql_open;
	struct radio_value tone;
	struct radio_value tsql;
	struct radio_value tone_freq;
	struct radio_value tsql_freq;
	struct radio_value tone_type;
	struct radio_value dtcs;
	struct radio_value comp_level;	/* Compressor Level: 0-255 */
	struct radio_value ssb_tx_bw;	/* SSB TX Bandwidth: 0 wide, 1 mid, 2 narrow */
	struct radio_value xfc;
	struct radio_value rit_on;
	struct radio_value rit_tx;	/* dTX: RIT TX Status */
	struct radio_value rit_hz;	/* RIT Frequency in Hz, -9999 to +9999 */

	//
	// Addition 17 (2026-11-28): the VOX levels, for a client's settings dialog
	//
	struct radio_value vox_gain;	/* Vox Gain: 0-255 */
	struct radio_value anti_vox;	/* Anti-Vox Gain: 0-255 */
	struct radio_value mem_channel;	/* Memory Mode: the selected memory channel (addition 18) */
	struct radio_value scope_during_tx;	/* Scope During TX: the scope runs in TX (addition 20) */
	struct radio_value scope_avg;		/* Scope Averaging (addition 41): 0 off, 1-3 the rig averages 2-4 sweeps */

	uint32_t frames_decoded;
	uint32_t frames_unmatched;
	uint32_t scope_rows;
	uint32_t scope_dropped;
};
