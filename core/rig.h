// SPDX-License-Identifier: GPL-3.0-or-later
//
// Rig layer on top of the CI-V stream: model detection, rig file, command
// queue with wfview's priority scheduler, CI-V frame parsing and decoding
// into struct radio_state.
//
// Ports of wfview main src/cachingqueue.cpp (scheduler),
// src/radio/icomcommander.cpp (parseData / parseCommand / receiveCommand),
// src/rigcommander.cpp (getMeterCal) and src/MainController.cpp
// (initial queue), wfview is copyright 2017-2026 Elliott H. Liggett (W6EL)
// and Phil Taylor (M0VSE), GPLv3.
//
// Network thread only.
//

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdint.h>

#include "core/rigfile.h"
#include "core/scope.h"
#include "model/radio_state.h"

#define RIG_CONTROLLER_ADDR	0xe1
#define RIG_QUEUE_MAX		256
#define RIG_VAL_MAX		32	/* value bytes of a queued item: CW text, 30 characters (addition 16) */
#define RIG_MAX_MEMORIES	128	/* memory channels kept (addition 18) */
#define RIG_SLOW_MAX		96	/* values read again on idle ticks (addition 25) */
#define RIG_PRIO_COUNT		24

enum rig_prio {
	RIG_PRIO_NONE = 0,
	RIG_PRIO_IMMEDIATE = 1,
	RIG_PRIO_HIGHEST = 2,
	RIG_PRIO_HIGH = 3,
	RIG_PRIO_SQUELCH = 4,	/* addition 82: the squelch status, two of Highest's ticks a round while receiving */
	RIG_PRIO_MEDIUM_HIGH = 5,
	RIG_PRIO_MEDIUM = 7,
	RIG_PRIO_MEDIUM_LOW = 11,
	RIG_PRIO_LOW = 19,
	RIG_PRIO_LOWEST = 23
};

struct rig_item {
	int cmd;		// index into rig_def.cmds, RIG_CMD_ID for Transceiver ID before caps
	uint8_t receiver;
	bool recurring;
	bool has_value;
	int value;		// for the min/max range check (int-like values only)
	bool range_check;
	bool arg;		// addition 18: val goes with a get (Memory Contents: the channel)
	uint8_t vlen;		// encoded value bytes appended after the command
	uint8_t val[RIG_VAL_MAX];
};

#define RIG_CMD_ID	(-2)

struct rig_queue_slot {
	size_t n;
	struct rig_item items[RIG_QUEUE_MAX];	// front = index 0, taken from the back
};

struct rig_events {
	int (*send)(void *ctx, const uint8_t *civ, size_t len);
	void (*changed)(void *ctx, uint32_t groups);
	void (*error)(void *ctx, const char *msg);
	void *ctx;
};

struct rig {

	//
	// Wiring
	//
	struct rig_events ev;
	char rig_dir[512];
	uint32_t baudrate;
	int poll_ms_user;

	//
	// Rig
	//
	bool have_caps;
	bool failed;
	uint8_t civ_addr;
	struct rig_def def;
	int kind[RIG_MAX_CMDS];

	//
	// Queue
	//
	struct rig_queue_slot q[RIG_PRIO_COUNT];
	unsigned int counter;
	int interval_ms;
	int64_t t_next;
	bool scope_seen;	// a scope row came since the rig file loaded: Scope On/Off no longer recurring

	// Addition 25: the read-once values (no rig file polls them), read again one by one
	// on ticks whose slot is empty, so a change made on the rig shows within seconds
	struct { int cmd; uint8_t receiver; } slow[RIG_SLOW_MAX];
	size_t n_slow;
	size_t slow_next;

	// Addition 27: the band exchange of a two-receiver rig without Command29 (IC-9700):
	// the unselected band read by selecting it a moment (VFO Main / Sub Select), each step
	// after the rig's answer, never in TX. Its values go to rx[1], as Command29 rigs'
	bool scope_want;	// the scope rows wanted (rig_set_scope_data; on by default, addition 94)
	bool xchg_on;		// wanted (rig_set_band_exchange; on by default)
	FILE *trace;		// addition 31: every CI-V frame sent and received, or NULL
	bool xchg_capable;	// the rig file has what it takes
	int xchg_step;		// 0 idle, 1 other band selected, 5 checked, 2 its freq, 3 its mode, 4 back
	bool xchg_due;		// the answer of this step came: the next one after the frame
	bool xchg_ng;		// that answer was an NG (FA)
	int64_t xchg_next_ms;
	int64_t xchg_deadline_ms;
	int xchg_sel[2];	// VFO Main Select, VFO Sub Select
	int xchg_freq;		// Selected Freq, else Freq Get
	int xchg_mode;		// Selected Mode, else Mode Get
	int xchg_band;		// VFO Main/Sub Band: the check that the rig changed bands (addition 32)
	int xchg_target;	// the band selected for the moment (0 MAIN, 1 SUB)
	int xchg_seen;		// what the check read, -1 nothing yet
	int xchg_tries;		// checks so far this exchange
	bool xchg_broken;	// the rig acked a band select but stayed: no more exchanges this connection
	bool xchg_direct;	// addition 35: SUB is selected, read with no band change and none back
	int xchg_quiet_bsr;	// addition 49: step 6, SUB read from its band's stacking register (this code)
	int xchg_bstack;	// Band Stacking Reg, -1 none
	int xchg_ms;		// between SUB reads: C_XCHG_MS, longer on the IC-7110 (2026-12-19)
	int swr_high;		// addition 52: SWR readings in a row at 3:1 or more while transmitting

	// Addition 59: commands the rig refuses (FA) that it otherwise always answers (an IC-9700
	// in a DV gateway mode): their reads sent and not answered yet, answered FA in a row,
	// the last answer with data; change groups set outside parse_command's returns
	int refuse_pending;
	int refuse_run;
	int64_t data_ms;
	uint32_t chg_extra;
	int64_t refuse_tx_ms;	// addition 59: last seen keyed; refusals around TX not counted

	//
	// Frame reassembly across CI-V packets
	//
	size_t in_len;
	uint8_t in[2048];

	//
	// Scope
	//
	struct scope_asm scope[RADIO_MAX_RX];

	//
	// State
	//
	struct radio_state st;
	struct radio_scope_row row[RADIO_MAX_RX];
	uint32_t row_seq;

	//
	// Memory channels read (addition 18), by channel - MemStart
	//
	struct radio_memory mem[RIG_MAX_MEMORIES];
	int mem_group;		// addition 54: the band group the table holds (MemGroups rigs: IC-9700), 0 none
	int mem_group_user;	// addition 60: the group picked with GROUP down / up (Memory Group), -1 none
	int mem_group_band;	// addition 62: MAIN's band group when another band's memories were picked to browse
	uint32_t mem_seq;
	// Addition 68: channels to write as the client gave them (a queue item names the slot)
	struct { bool used; uint8_t n; uint8_t d[RADIO_MEM_RAW]; } memw[8];

	// Addition 69: the DV receive reads (20 00-02 with 02), polled only while a receiver is in
	// DV, round as status, call, status, message; an FA to one is not a refusal (addition 59)
	int dvrx_cmd[6];	/* DV RX Status, Call, Message, GPS, GPS Message (70), GPS Position (71); -1 none */
	int64_t dvrx_my_next_ms;	/* addition 71: the next read of the own position */
	int dvrx_step;
	int64_t dvrx_next_ms;
	int dvrx_pending;	/* sent, not answered yet */

	//
	// Scope fixed edges read (addition 20), by range - 1 and edge - 1
	//
	struct radio_scope_edge edge[RIG_MAX_EDGE_RANGES][4];
	uint32_t edge_seq;

	//
	// The last band stacking register read (addition 39)
	//
	struct radio_band_stack bstack;
	uint32_t bstack_seq;
	struct radio_band_stack bstack_reg[3];	// addition 57: registers 1-3 as last read, any band
	uint32_t bstack_reg_seq;
};

//
// Lifecycle
//

void rig_init(struct rig *r, const char *rig_dir, uint32_t baudrate, int poll_ms,
		const struct rig_events *ev, int64_t now_ms);

//
// Traffic and timers
//

void rig_input(struct rig *r, const uint8_t *civ, size_t len, int64_t now_ms);
void rig_tick(struct rig *r, int64_t now_ms);
int64_t rig_next_deadline(const struct rig *r);

//
// Queue access (used by phase 4 controls)
//

int rig_cmd_index(const struct rig *r, const char *type);
void rig_queue_add(struct rig *r, enum rig_prio prio, const struct rig_item *it, bool unique);

//
// Controls (phase 4). Return 0 queued, RIG_ERR_* otherwise.
//

#define RIG_ERR_NO_CAPS		(-1)
#define RIG_ERR_UNSUPPORTED	(-2)
#define RIG_ERR_RANGE		(-3)
#define RIG_ERR_BUSY		(-4)	/* addition 68: no room now, try again */

int rig_set_freq(struct rig *r, uint8_t vfo, uint64_t hz);
int rig_tune(struct rig *r, uint8_t vfo, int steps, uint32_t step_hz);
int rig_set_rx_freq(struct rig *r, uint8_t rx, uint64_t hz);	/* rx: 0 selected, 1 unselected receiver */
int rig_tune_rx(struct rig *r, uint8_t rx, int steps, uint32_t step_hz);
int rig_set_mode(struct rig *r, uint8_t vfo, int mode_num, int data, int filter);
int rig_set_value(struct rig *r, const char *type, uint8_t receiver, int value);

// Addition 72: as a type for rig_set_value (and session_set_value), 0 / 1: RX-ANT of the
// antenna in use (12 aa rr; IC-7610, 785x, 7760), RIG_ERR_UNSUPPORTED where the rig sends
// no RX-ANT byte. Shown in the state as antenna_rx
#define RIG_RX_ANT	"Antenna RX-ANT"

// Addition 82 (2026-12-20): a receiver busy for an RX lamp (green as RS-BA1): a squelch
// open (sql_open, the rig's or any receiver's), or no squelch status known at all (a rig
// file with neither 15 01 nor 15 05: busy while receiving, as before). Not transmit: the
// caller shows TX
bool rig_rx_busy(const struct radio_state *st);

int rig_set_span(struct rig *r, uint8_t receiver, uint32_t half_span_hz);

// Addition 16: CW text (Send CW, 30 characters a frame; letters, digits and the
// characters the rig keys, the rest dropped) and stopping it (also drops what waits)
int rig_send_cw(struct rig *r, const char *text);
int rig_stop_cw(struct rig *r);

// Memory channels (addition 18): read one (Memory Contents, answered into the table),
// select one (Memory Mode: the rig goes to that channel), the last read of one
int rig_read_memory(struct rig *r, int channel);
int rig_select_memory(struct rig *r, int channel);
bool rig_get_memory(const struct rig *r, int channel, struct radio_memory *out);

// Addition 19: select the channel, then Memory Write (the selected receiver's VFO into
// it), Memory to VFO or Memory Clear, in that order through the queue
int rig_memory_action(struct rig *r, int channel, const char *action);

// Addition 68: a channel written as the rig answered another (radio_memory.raw), the channel
// number put in; empty: cleared. RIG_ERR_BUSY: eight writes waiting, try again
int rig_write_memory_raw(struct rig *r, int channel, const uint8_t *raw, size_t len);

// Addition 83 (2026-12-22): a channel's name set, the rest of the channel as the rig holds
// it (its own record as read, MemFormat z: 16 characters on the IC-705 / 7110 / 9700, 10 on
// the IC-7610 / 785x). Printable ASCII, padded with spaces; RIG_ERR_RANGE when it does not
// fit, RIG_ERR_UNSUPPORTED when the channel is empty or not read yet. Read back after
int rig_write_memory_name(struct rig *r, int channel, const char *name);

// Addition 84 (2026-12-22): a channel edited in place: the fields of e that are given
// (radio_state.h struct radio_mem_edit) set, the rest as the rig holds it; an empty channel
// made from scratch. RIG_ERR_RANGE for a value the rig cannot take. Read back after
int rig_write_memory_edit(struct rig *r, int channel, const struct radio_mem_edit *e);
// WRITE: the channel made from what the rig is on (frequency, mode, filter, data, duplex,
// offset, tones, UR / R1 / R2) over a channel read as the template, written as Memory
// Contents (2026-12-12: MW copies the VFO, not the DR repeater); RIG_ERR_UNSUPPORTED when
// nothing is read to lay it on (then MW)
int rig_write_memory_current(struct rig *r, int channel);

// Addition 60: the memory group down (-1) / up (+1), round, on a rig with Memory Group
int rig_memory_group_step(struct rig *r, int dir);

// Addition 61: a band stacking register's tone and duplex set (after its frequency and mode)
int rig_band_stack_apply(struct rig *r, uint8_t receiver, const struct radio_band_stack *b);

// Addition 64: D-STAR UR / R1 / R2 set (8 characters each, space padded; printable ASCII)
int rig_set_dv_tx(struct rig *r, const char *ur, const char *r1, const char *r2);

// Scope fixed edges (addition 20): read one (range 1.., edge 1-4; the answer lands in
// the table), set one (low and high in Hz, then read back), the last read of one
int rig_read_fixed_edge(struct rig *r, int range, int edge);
int rig_set_fixed_edge(struct rig *r, int range, int edge, uint64_t low_hz, uint64_t high_hz);
bool rig_get_fixed_edge(const struct rig *r, int range, int edge, struct radio_scope_edge *out);
int rig_get(struct rig *r, const char *type, uint8_t receiver);

// Addition 39: read a band's latest band stacking register (1A 01 band 01; band the rig
// file's BSR of that band). The answer lands in bstack, bstack_seq counts the answers
int rig_read_band_stack(struct rig *r, int bsr);
// Addition 57: one register (1-3) of a band; the answers land in bstack_reg[reg - 1],
// bstack_reg_seq counts them (register 1 also in bstack, as the band key's)
int rig_read_band_stack_reg(struct rig *r, int bsr, int reg);
uint64_t rig_round_frequency(uint64_t freq, int steps, uint32_t step_hz);

//
// TX (phase 5)
//

int rig_ptt(struct rig *r, bool on);
int rig_ptt_off_now(struct rig *r);

// Addition 95: the sets asked right after rig_sets_only() are all that rig_set_now() sends,
// one a call: before a disconnect nothing else still waiting (a PTT) goes out
void rig_sets_only(struct rig *r);
bool rig_set_now(struct rig *r);	// false: none left
bool rig_has_ptt(const struct rig *r);

// Addition 27: the band exchange (see struct rig) on / off; on by default
void rig_set_scope_data(struct rig *r, bool on);	/* addition 94: the scope rows wanted; on by default */
void rig_set_band_exchange(struct rig *r, bool on);
bool rig_band_exchange_active(const struct rig *r);	/* the rig can and it is on */

// Addition 31: every CI-V frame sent ("civ >") and received ("civ <") in hex to out, NULL off
void rig_set_trace(struct rig *r, FILE *out);
