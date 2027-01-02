// SPDX-License-Identifier: GPL-3.0-or-later
//
// One connection to one rig behind a wfview server: owns the three UDP
// sockets and the network thread, wires control, CI-V and audio streams.
//

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/control.h"
#include "model/radio_state.h"

struct rig_def;

#define SESSION_HOST_MAX	256

struct profile {

	//
	// Server
	//
	char host[SESSION_HOST_MAX];
	uint16_t port_control;
	// Addition 93 (2026-12-25): a second address, "host" or "host:port" (port_control
	// without one), "" none: tried when host does not resolve or gives no answer, e.g.
	// the rig's own address where the router has no hairpin NAT for the public one
	char host_alt[SESSION_HOST_MAX];

	//
	// Credentials
	//
	char username[PASSCODE_MAX + 1];
	char password[PASSCODE_MAX + 1];
	char client_name[9];

	//
	// Audio request
	//
	uint8_t rx_codec;
	uint32_t rx_sample;
	uint16_t rx_latency;
	uint8_t tx_codec;
	uint32_t tx_sample;
	uint16_t tx_latency;

	//
	// Playback device rate (0 = no RX audio pipeline)
	//
	uint32_t dev_rate;

	//
	// Rig files directory and polling interval (0 = derive from baud rate, as wfview)
	//
	char rig_dir[256];
	int poll_ms;

	//
	// TX (phase 5): capture device rate (0 = no TX audio), PTT settings as
	// wfview EnablePTT / PTTTimeoutEnabled / PTTTimeoutSeconds, heartbeat
	// guard for hold-to-talk (0 = off), mic gain in percent
	//
	uint32_t cap_rate;
	bool enable_ptt;
	bool ptt_timeout_enabled;
	int ptt_timeout_s;
	int ptt_heartbeat_ms;
	unsigned int mic_gain;
	unsigned int rx_gain;	/* RX audio after the volume, 100-1600 % (0: 100), soft limited (2026-12-12) */

	//
	// The rig's DATA OFF MOD input to LAN while connected (2026-11-15, as x6100_trx
	// --remote-tx-dummy): asked once the rig file is in, set to the rig file's LAN
	// input, the old value sent back at the disconnect. Without it a rig left on MIC
	// takes hardly any of the LAN audio
	//
	bool lan_mod;
};

enum session_state {
	SESSION_IDLE,
	SESSION_RESOLVING,
	SESSION_CONNECTING,
	SESSION_CONNECTED,
	SESSION_RADIO_GONE,
	SESSION_LOST,
	SESSION_FAILED,
	SESSION_CLOSED
};

enum session_reason {
	SESSION_REASON_NONE,
	SESSION_REASON_RESOLVE,
	SESSION_REASON_SOCKET,
	SESSION_REASON_AUTH,
	SESSION_REASON_CONN_FAILED,
	SESSION_REASON_IN_USE,
	SESSION_REASON_LINK_LOST,
	SESSION_REASON_UNKNOWN_MODEL
};

struct session_info {

	//
	// State
	//
	enum session_state state;
	enum session_reason reason;
	enum control_state control_state;
	char status[CONTROL_STATUS_LEN];
	bool host_alt;		/* on the profile's second address (addition 93) */

	//
	// Radio
	//
	char radio_name[33];
	uint8_t civ_addr;
	uint32_t baudrate;
	char connection[17];
	uint16_t civ_port;
	uint16_t audio_port;

	//
	// Counters
	//
	uint32_t ayt_count;
	uint32_t civ_frames;
	uint32_t audio_packets;
	uint32_t audio_dropped_late;
	int audio_lateness_ms;
	int audio_latency_ms;
	uint32_t audio_underruns;
	uint32_t audio_overrun_frames;
	uint32_t audio_decode_errors;
	float audio_peak;
	uint8_t rx_codec;
	uint32_t retransmitted;
	uint32_t requests_sent;
	int rtt_ms;		// addition 37: the control stream's ping round trip, smoothed; -1 none yet
	uint32_t packets_sent;	// tracked packets sent, all streams
	uint32_t packets_lost;	// of those, asked for again by the radio (wfview's loss)

	//
	// Controls
	//
	uint32_t ctl_queued;
	uint32_t ctl_rejected;
	int ctl_last_error;

	//
	// TX (phase 5)
	//
	bool tx_available;
	bool tx_refused;	/* the server offers no TX audio: another client holds it (wfserver gives TX to the first; 2026-11-20) */
	bool ptt;
	int ptt_remaining_s;
	uint8_t tx_codec;
	uint32_t tx_sample;
	uint32_t tx_packets;
	uint32_t tx_bytes;
	uint32_t tx_blocks;
	uint32_t tx_encode_errors;
	uint32_t tx_overrun_frames;
	float tx_peak;
	float tx_rms;
	uint32_t tx_notices;
	char tx_notice[64];
};

struct session_hooks {

	//
	// Called on the network thread; must only post to another thread
	//
	void (*notify)(void *ctx);
	void (*civ_data)(void *ctx, const uint8_t *civ, size_t len);
	void (*audio_data)(void *ctx, uint32_t seq, const uint8_t *payload, size_t len);
	void (*audio_start)(void *ctx);
	void (*audio_stop)(void *ctx);

	void *ctx;
};

struct session;

//
// Session lifecycle
//

int session_connect(struct session **out, const struct profile *p, const struct session_hooks *h);
void session_disconnect(struct session *s);

//
// State reporting
//

void session_get_info(struct session *s, struct session_info *out);
const char *session_state_name(enum session_state st);
const char *session_reason_name(enum session_reason r);
const char *control_state_name(enum control_state st);

//
// CI-V out (any thread)
//

int session_civ_send(struct session *s, const uint8_t *civ, size_t len);

// The rig on / off: CI-V 18 01 (after a run of FE, as wfview) / 18 00 to the address from
// the login, also in standby (no rig file needed); 0 queued. Addition 38: after off the rig
// layer starts afresh (no rig file, the ID asked again until the rig is on), so the link stays
// while the rig is in standby
int session_power(struct session *s, int on);

//
// RX audio (device callback / any thread)
//

void session_audio_read(struct session *s, float *out, size_t frames);
void session_set_volume(struct session *s, uint8_t volume);
void session_set_audio_route(struct session *s, int route);	/* AUDIO_ROUTE_*: two-channel RX */
void session_set_rx_volume(struct session *s, int rx, uint8_t volume);	/* addition 26: MAIN / SUB level, 0 mutes */
// RX output gain after the volume, 100-1600 % (0 to +24 dB), soft limited (2026-12-12)
void session_set_rx_gain(struct session *s, unsigned int pct);

// Addition 36: a receiver's received audio (0 MAIN, 1 SUB; one channel: the same) since
// the last call, before AF and MUTE, at session_rx_tap_rate (0: no stream); one reader
// per receiver, for a decoder in the app
size_t session_rx_tap(struct session *s, int rx, float *out, size_t max);
uint32_t session_rx_tap_rate(struct session *s);
// Addition 66: the TX tap, as the RX tap: while keyed the audio as it goes to the rig (gain,
// test tone, mute applied; before resampling and the codec), the mic with its gain while
// not; at session_tx_tap_rate (0: no capture); one reader
size_t session_tx_tap(struct session *s, float *out, size_t max);
uint32_t session_tx_tap_rate(struct session *s);

//
// Radio state (any thread): consistent snapshots
//

void session_get_state(struct session *s, struct radio_state *out);
bool session_get_scope_row(struct session *s, int receiver, struct radio_scope_row *out);

//
// Controls (any thread, non-blocking). Queued to the network thread; the
// result shows up as a state change. Rejections there are counted in
// session_info.ctl_rejected / ctl_last_error.
//

#define SESSION_ERR_LOCKED	(-10)
#define SESSION_ERR_FULL	(-11)
#define SESSION_ERR_NO_TX	(-12)
#define SESSION_ERR_PTT_DISABLED	(-13)
#define SESSION_ERR_NOT_CONNECTED	(-14)
#define SESSION_ERR_TX_INHIBIT	(-15)	/* addition 86: WFM or airband, the rig cannot transmit there */

enum session_ctl_op {
	SESSION_CTL_FREQ,
	SESSION_CTL_TUNE,
	SESSION_CTL_MODE,
	SESSION_CTL_VALUE,
	SESSION_CTL_SPAN,
	SESSION_CTL_GET,
	SESSION_CTL_PTT,
	SESSION_CTL_ATU_TUNE,
	SESSION_CTL_CAPTURE_LOST,
	SESSION_CTL_RX_FREQ,
	SESSION_CTL_RX_TUNE,
	SESSION_CTL_CW,		/* addition 16: name = up to 30 characters, a = 1 stop */
	SESSION_CTL_MEM,	/* addition 18: a = channel, b = 0 read, 1 select, 2 write, 3 to VFO, 4 clear (19) */
	SESSION_CTL_EDGE,	/* addition 20: a = range, b = edge, vfo = 0 read / 1 set, u = low, c = high */
	SESSION_CTL_BSTACK,	/* addition 39: a = the band's BSR code */
	SESSION_CTL_MEM_GROUP,	/* addition 60: a = -1 / +1, the memory group down / up */
	SESSION_CTL_BSTACK_APPLY,	/* addition 61: vfo = receiver, a = flags and modes, b / c = tone / TSQL, u = offset */
	SESSION_CTL_DV_TX,	/* addition 64: name = UR, R1, R2, 8 characters each */
	SESSION_CTL_MEM_RAW,	/* addition 68: a = channel, blob = its bytes as read for another */
	SESSION_CTL_MEM_NAME,	/* addition 83: a = channel, name = its new name */
	SESSION_CTL_MEM_EDIT	/* addition 84: a = channel, blob = a struct radio_mem_edit */
};

int session_set_freq(struct session *s, uint8_t vfo, uint64_t hz);
int session_tune(struct session *s, uint8_t vfo, int steps);

// One receiver of a two-receiver rig: rx 0 the selected, 1 the unselected one (as
// radio_state.rx[]); RX Frequency with the receiver byte (addition 9)
int session_set_rx_freq(struct session *s, uint8_t rx, uint64_t hz);
int session_tune_rx(struct session *s, uint8_t rx, int steps);
int session_set_mode(struct session *s, uint8_t vfo, int mode_num, int data, int filter);
int session_set_value(struct session *s, const char *type, uint8_t receiver, int value);
int session_set_span(struct session *s, uint8_t receiver, uint32_t half_span_hz);
int session_get_value(struct session *s, const char *type, uint8_t receiver);

// Addition 95: a mode or value the rig gets when the session is disconnected (up to four, in
// order), after PTT off and before the link closes; nothing else still queued goes out then
int session_at_end_mode(struct session *s, uint8_t vfo, int mode_num, int data, int filter);
int session_at_end_value(struct session *s, const char *type, uint8_t receiver, int value);

//
// Client-side settings (any thread)
//

void session_set_step(struct session *s, uint32_t hz);
uint32_t session_get_step(struct session *s);
void session_set_freq_lock(struct session *s, bool locked);
bool session_get_freq_lock(struct session *s);

// Addition 27: on a two-receiver rig without Command29 (IC-9700) the other band is read by
// selecting it a moment every few seconds (never in TX); on by default
void session_set_band_exchange(struct session *s, bool on);

// Addition 94: the scope rows wanted; on by default. Off: the rig sends none (27 11 00), its
// own scope stays as it is; on again: scope and data output on, as at the connect
void session_set_scope_data(struct session *s, bool on);

// Addition 31: every CI-V frame sent and received, in hex on stderr; off by default
void session_set_trace(struct session *s, bool on);

//
// TX (phase 5, UI thread, non-blocking). PTT on needs a connected session,
// a TX path (radio announced TX, codec usable, capture rate set) and
// enable_ptt. With ptt_heartbeat_ms set, PTT is released when no
// heartbeat arrives within that time while keyed.
//

int tx_ptt(struct session *s, int on);
int tx_ptt_heartbeat(struct session *s);
int tx_tune(struct session *s);

// Addition 86 (2026-12-22): no TX request where the rig cannot transmit: WFM (receive only)
// and the airband, 108-137 MHz (any mode). Other frequencies go to the rig, out of the
// amateur bands too; the rig refuses what it must. The TX frequency is MAIN's VFO A, VFO B
// with split. True with why ("WFM", "AIRBAND") when inhibited; tx_ptt / tx_tune then return
// SESSION_ERR_TX_INHIBIT. A pure check on a state, for clients to grey PTT / TUNE too
bool session_tx_inhibited(const struct radio_state *st, const char **why);
void tx_set_mic_gain(struct session *s, int percent);
void tx_set_test_tone(struct session *s, int on);	/* 1 kHz at -6 dBFS in place of the mic */
struct tx_audio_source;
void tx_set_source(struct session *s, const struct tx_audio_source *src);	/* addition 97: a signal in place of the mic (tx_audio.h), NULL: the mic */
void tx_set_mic_mute(struct session *s, int on);	/* silence in place of the mic */
int session_send_cmd(struct session *s, const char *type);	/* a rig file command without a value */

// CW text through the rig (addition 16): Send CW, 30 characters a frame, in order;
// stop drops what has not gone out and stops the rig sending
int session_send_cw(struct session *s, const char *text);
int session_stop_cw(struct session *s);

// Memory channels (addition 18): read one from the rig (the answer lands in the table),
// select one (the rig goes to it: Memory Write / Memory to VFO / Memory Clear act on
// it), the last read of one. The rig file gives the range: rig def mem_start, memories
int session_read_memory(struct session *s, int channel);
int session_select_memory(struct session *s, int channel);
bool session_get_memory(struct session *s, int channel, struct radio_memory *out);
uint32_t session_memory_seq(struct session *s);	/* changes when a channel was read */

// Addition 19: select the channel and write the selected receiver's VFO into it (Memory
// Write), recall it to the VFO (Memory to VFO) or clear it (Memory Clear), in order
int session_write_memory(struct session *s, int channel);
int session_recall_memory(struct session *s, int channel);
int session_clear_memory(struct session *s, int channel);
// Addition 60: the memory group down (-1) / up (+1), round, on a rig with Memory Group (08 A0:
// IC-705, IC-905); radio_state.mem_group shows the group the channels are read from
int session_memory_group_step(struct session *s, int dir);
// Addition 61: a band stacking register's tone and duplex set on the receiver, after the
// client set its frequency and mode (the register list's pick)
int session_band_stack_apply(struct session *s, uint8_t receiver, const struct radio_band_stack *b);
// Addition 64: D-STAR UR / R1 / R2 set (a route from core/dv.h: dv_route_make)
int session_set_dv_tx(struct session *s, const char *ur, const char *r1, const char *r2);
// Addition 68: a memory channel written with another's bytes as read (radio_memory.raw), the
// channel number put in by the core; empty: cleared. Then read back
int session_memory_write_raw(struct session *s, int channel, const uint8_t *raw, size_t len);
// Addition 83: a channel's name set (rig_write_memory_name; the channel read and not
// empty), the rest of it unchanged. Then read back
int session_memory_name(struct session *s, int channel, const char *name);
// Addition 84: a channel edited in place (rig_write_memory_edit: frequency, mode, filter,
// data, tone, name; an empty channel made). Then read back
int session_memory_edit(struct session *s, int channel, const struct radio_mem_edit *e);

// Scope fixed edges (addition 20): the rig file's edge ranges (rig def n_edge_ranges,
// rigfile_edge_range_hz), four edges each; read one from the rig, set one (low and high
// in Hz, read back), the last read of one
int session_read_fixed_edge(struct session *s, int range, int edge);
int session_set_fixed_edge(struct session *s, int range, int edge, uint64_t low_hz, uint64_t high_hz);
bool session_get_fixed_edge(struct session *s, int range, int edge, struct radio_scope_edge *out);
uint32_t session_fixed_edge_seq(struct session *s);

// Addition 39: read a band's latest band stacking register (bsr: the rig file band's BSR);
// the last answer and a count of the answers (it changes when one comes)
int session_read_band_stack(struct session *s, int bsr);
bool session_get_band_stack(struct session *s, struct radio_band_stack *out);
uint32_t session_band_stack_seq(struct session *s);
int session_read_band_stack_reg(struct session *s, int bsr, int reg);	/* addition 57: register 1-3 */
uint32_t session_get_band_stack_regs(struct session *s, struct radio_band_stack out[3]);
void tx_set_ptt_timeout(struct session *s, int enabled, int seconds);

//
// TX capture (capture device callback / platform)
//

void tx_capture_write(struct session *s, const float *in, size_t frames, int channels);
void tx_capture_lost(struct session *s);

//
// Rig definition of the detected model (UI thread). Valid while
// radio_state.rig_valid is set; the definition does not change until the
// session ends.
//

const struct rig_def *session_rig_def(struct session *s);
