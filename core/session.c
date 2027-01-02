// SPDX-License-Identifier: GPL-3.0-or-later
//
// One connection to one rig behind a wfview server.
//
// Network thread: poll() on the three sockets and a wake pipe, dispatch
// datagrams, run timers. The rest of the app talks to it through
// session_get_info() (snapshot under a mutex), the CI-V out queue, and hooks.
//
// Deviation from wfview (phase 1 spec section 13): link loss. Once the server
// has answered, nothing received on any stream for 15 s ends the session
// as SESSION_LOST.
//

#include "core/session.h"

#include <errno.h>
#include <poll.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "core/audio_rx.h"
#include "core/audio_stream.h"
#include "core/civ_stream.h"
#include "core/rig.h"
#include "core/tx_audio.h"
#include "core/udp_socket.h"

#define C_POLL_MAX_MS		500
#define C_LINK_LOSS_MS		(PROTO_STALE_CONNECTION_S * 1000)
#define C_AUDIO_LOSS_MS		5000	/* no audio data this long (not around TX): the link lost (2026-11-18) */
#define C_CIV_QUEUE		8192
#define C_CTL_QUEUE		64
#define C_END_QUEUE	4	/* addition 95 */
#define C_TX_POLL_MS		10
#define C_LINGER_MS		1000	/* after the shutdown, before the sockets close */
#define C_BYE_PERIOD_MS		250	/* disconnect repeated at this period ... */
#define C_BYE_REPEATS		3	/* ... this many times in all */
#define C_BUSY_RETRIES		10	/* "busy" without another client: log in again ... */
#define C_BUSY_GAP_MS		1000	/* ... this long after the last try at the least */

struct ctl_cmd {
	enum session_ctl_op op;
	uint8_t vfo;
	uint64_t u;
	int a;
	int b;
	int c;
	char name[RIG_NAME_LEN];
	uint8_t blob[RADIO_MEM_RAW];	/* addition 68: a memory channel's bytes */
	uint8_t blob_n;
};

// One of the addresses to try (addition 93)
struct target {
	char host[SESSION_HOST_MAX];
	uint16_t port;
	uint32_t ip;		/* host order, 0 not resolved yet */
};

struct session {

	//
	// Configuration and hooks
	//
	struct profile prof;
	struct session_hooks hooks;
	uint32_t peer_ip;
	struct target target[2];	/* addition 93: host, host_alt */
	int n_target;
	int target_cur;
	bool heard;		/* something came from the rig: this address stays */
	int64_t t_target;	/* on this address since */

	//
	// Thread
	//
	pthread_t thread;
	pthread_mutex_t lock;
	int wake[2];
	atomic_int stop;

	//
	// Sockets
	//
	struct udp_socket u_ctl;
	struct udp_socket u_civ;
	struct udp_socket u_audio;

	//
	// Streams
	//
	struct control ctl;
	struct civ_stream civ;
	struct audio_stream audio;
	struct audio_rx *arx;
	struct rig rig;
	bool rig_active;
	bool streams_open;

	//
	// Link supervision: per stream (control, CI-V), not on any datagram: the IC-7851
	// dropped control and CI-V and kept sending audio, so the link looked alive
	//
	int64_t t_streams_open;
	int peer_closed;	/* 1 + stream (0 control, 1 CI-V, 2 audio): the rig sent a disconnect */
	int busy_retries;	/* logins again after "busy" without another client */

	//
	// DATA OFF MOD and DATA1 MOD to LAN while connected (prof.lan_mod; lanmod_*)
	//
	struct lanmod_slot {
		int state;		/* LM_* */
		int old;		/* the rig's own value, sent back at the disconnect */
		int tries;
		int64_t ask_ms;
		atomic_int seen;	/* the rig's answer, -1 none yet */
		uint8_t cmd[8];
		size_t cmd_n;
	} lm[2];
	int lm_cur;		/* the slot being asked or set, one after the other */
	int lm_reg;		/* the rig file's LAN input value */
	unsigned int rand_state;

	//
	// CI-V out queue (under lock): length-prefixed messages
	//
	size_t civq_len;
	uint8_t civq[C_CIV_QUEUE];

	//
	// Snapshot (under lock)
	//
	struct session_info info;
	struct radio_state state;
	struct radio_scope_row rows[RADIO_MAX_RX];
	struct radio_memory mem[RIG_MAX_MEMORIES];	/* addition 18: as the rig last read them */
	uint32_t mem_seq;
	struct radio_scope_edge edge[RIG_MAX_EDGE_RANGES][4];	/* addition 20 */
	uint32_t edge_seq;
	struct radio_band_stack bstack;	/* addition 39 */
	uint32_t bstack_seq;
	struct radio_band_stack bstack_reg[3];	/* addition 57 */
	uint32_t bstack_reg_seq;

	//
	// Control queue (under lock) and client-side settings
	//
	size_t ctlq_n;
	struct ctl_cmd ctlq[C_CTL_QUEUE];

	// Addition 95: the last sets, sent when the session is disconnected (under lock)
	size_t endq_n;
	struct ctl_cmd endq[C_END_QUEUE];
	atomic_uint step_hz;
	atomic_bool freq_lock;
	atomic_bool band_exchange;	/* addition 27: the IC-9700 SUB band read, copied to the rig each tick */
	atomic_bool scope_data;		/* addition 94: the scope rows wanted, copied to the rig each tick */
	atomic_bool trace;		/* addition 31: the CI-V trace to stderr, copied to the rig each tick */
	atomic_bool power_off;		/* addition 38: the rig switched off by us, the rig layer starts afresh */
	atomic_bool tx_mute;

	//
	// TX (network thread, settings atomic)
	//
	struct tx_audio *tx;
	bool tx_ready;
	bool ptt;
	bool rig_tx_prev;
	int64_t t_tx_last;	/* last seen transmitting (ours or the rig's): the audio check waits after it */
	int64_t t_ptt_timeout;
	atomic_llong last_heartbeat;
	atomic_bool ptt_timeout_en;
	atomic_int ptt_timeout_s;
};

const char *session_state_name(enum session_state st)
{
	switch (st) {
	case SESSION_IDLE:		return "idle";
	case SESSION_RESOLVING:		return "resolving";
	case SESSION_CONNECTING:	return "connecting";
	case SESSION_CONNECTED:		return "connected";
	case SESSION_RADIO_GONE:	return "radio disconnected";
	case SESSION_LOST:		return "link lost";
	case SESSION_FAILED:		return "failed";
	case SESSION_CLOSED:		return "closed";
	}

	return "?";
}

const char *session_reason_name(enum session_reason r)
{
	switch (r) {
	case SESSION_REASON_NONE:		return "none";
	case SESSION_REASON_RESOLVE:		return "host not found";
	case SESSION_REASON_SOCKET:		return "socket error";
	case SESSION_REASON_AUTH:		return "invalid username/password";
	case SESSION_REASON_CONN_FAILED:	return "connection failed";
	case SESSION_REASON_IN_USE:		return "radio in use";
	case SESSION_REASON_LINK_LOST:		return "link lost";
	case SESSION_REASON_UNKNOWN_MODEL:	return "unknown model";
	}

	return "?";
}

const char *control_state_name(enum control_state st)
{
	switch (st) {
	case CTL_STATE_AYT:		return "are-you-there";
	case CTL_STATE_READY_WAIT:	return "ready-wait";
	case CTL_STATE_LOGIN:		return "login";
	case CTL_STATE_AUTHENTICATED:	return "authenticated";
	case CTL_STATE_STREAM_REQ:	return "stream-request";
	case CTL_STATE_STREAMS_OPEN:	return "streams-open";
	case CTL_STATE_FAILED:		return "failed";
	case CTL_STATE_CLOSED:		return "closed";
	}

	return "?";
}

//
// Snapshot helpers (network thread)
//

static void notify(struct session *s)
{
	if (s->hooks.notify != NULL)
		s->hooks.notify(s->hooks.ctx);
}

//
// The IC-7850 and IC-7851 are one rig to us (one CI-V address, 0x8E, and one rig file,
// IC-785x): named IC-785x, as the rig file does, so the name does not change from the
// rig's own (at login) to the rig file's (once loaded). Other names as they come
//

static void radio_name_set(char *out, size_t n, const char *dev)
{
	if (strncmp(dev, "IC-7850", sizeof("IC-7850")) == 0 || strncmp(dev, "IC-7851", sizeof("IC-7851")) == 0)
		snprintf(out, n, "%s", "IC-785x");
	else
		snprintf(out, n, "%.*s", (int)n - 1, dev);
}

static void update_info(struct session *s)
{
	struct session_info *i = &s->info;

	pthread_mutex_lock(&s->lock);
	i->control_state = s->ctl.state;
	snprintf(i->status, sizeof(i->status), "%s", s->ctl.status);
	radio_name_set(i->radio_name, sizeof(i->radio_name), s->ctl.dev_name);
	i->civ_addr = s->ctl.civ_id;
	i->baudrate = s->ctl.baudrate;
	memcpy(i->connection, s->ctl.connection, sizeof(i->connection));
	i->civ_port = s->ctl.civ_port;
	i->audio_port = s->ctl.audio_port;
	i->ayt_count = s->ctl.s.ayt_count;
	if (s->streams_open) {
		i->civ_frames = s->civ.frames_rx;
		i->audio_packets = s->audio.packets_rx;
		i->audio_dropped_late = s->audio.dropped_late;
		i->audio_lateness_ms = s->audio.s.ping_lateness_ms;
		if (s->arx != NULL) {
			struct audio_rx_stats st;

			audio_rx_get_stats(s->arx, &st);
			i->audio_latency_ms = st.latency_ms;
			i->audio_underruns = st.underruns;
			i->audio_overrun_frames = st.overrun_frames;
			i->audio_decode_errors = st.decode_errors;
			i->audio_peak = st.peak;
		}
		i->rx_codec = s->ctl.cfg.rx_codec;
	}
	i->tx_available = s->streams_open && s->tx_ready && s->rig_active && rig_has_ptt(&s->rig);
	i->tx_refused = s->streams_open && s->tx != NULL && s->ctl.tx_sample_rates < 2 && rig_has_ptt(&s->rig);
	i->ptt = s->ptt;
	i->ptt_remaining_s = 0;
	if (s->ptt && s->t_ptt_timeout != 0) {
		const int64_t left = s->t_ptt_timeout - clock_mono_ms();

		i->ptt_remaining_s = left > 0 ? (int)((left + 999) / 1000) : 0;
	}
	i->tx_codec = s->ctl.cfg.tx_codec;
	i->tx_sample = s->ctl.cfg.tx_sample;
	if (s->streams_open) {
		i->tx_packets = s->audio.packets_tx;
		i->tx_bytes = s->audio.bytes_tx;
	}
	if (s->tx != NULL) {
		struct tx_audio_stats ts;

		tx_audio_get_stats(s->tx, &ts);
		i->tx_blocks = ts.blocks;
		i->tx_encode_errors = ts.encode_errors;
		i->tx_overrun_frames = ts.overrun_frames;
		i->tx_peak = ts.peak;
		i->tx_rms = ts.rms;
	}
	i->retransmitted = s->ctl.s.stats.retransmitted;
	i->requests_sent = s->ctl.s.stats.requests_sent;
	i->rtt_ms = s->ctl.s.rtt_ms;	/* addition 37 */
	i->packets_sent = s->ctl.s.stats.sent;
	i->packets_lost = s->ctl.s.stats.lost;
	if (s->streams_open) {
		i->retransmitted += s->civ.s.stats.retransmitted + s->audio.s.stats.retransmitted;
		i->requests_sent += s->civ.s.stats.requests_sent + s->audio.s.stats.requests_sent;
		i->packets_sent += s->civ.s.stats.sent + s->audio.s.stats.sent;
		i->packets_lost += s->civ.s.stats.lost + s->audio.s.stats.lost;
	}
	pthread_mutex_unlock(&s->lock);
}

static void set_state(struct session *s, enum session_state st, enum session_reason r)
{
	pthread_mutex_lock(&s->lock);
	s->info.state = st;
	if (r != SESSION_REASON_NONE)
		s->info.reason = r;
	pthread_mutex_unlock(&s->lock);
	update_info(s);
	notify(s);
}

//
// TX (network thread)
//

static void tx_notice(struct session *s, const char *msg)
{
	pthread_mutex_lock(&s->lock);
	snprintf(s->info.tx_notice, sizeof(s->info.tx_notice), "%s", msg);
	s->info.tx_notices++;
	pthread_mutex_unlock(&s->lock);
	notify(s);
}

//
// PTT on / off as MainController::setPTT(): Transceiver Status, the PTT
// timeout armed on PTT on (never extended), stopped on PTT off
//

static int do_ptt(struct session *s, bool on, int64_t now)
{
	int rc;

	if (on && (!s->tx_ready || !s->rig_active))
		return SESSION_ERR_NO_TX;
	if (!s->rig_active)
		return RIG_ERR_NO_CAPS;

	rc = rig_ptt(&s->rig, on);
	if (rc != 0)
		return rc;

	if (on) {
		if (!s->ptt) {
			tx_audio_discard(s->tx);
			atomic_store(&s->last_heartbeat, now);
		}
		atomic_store(&s->tx_mute, true);
		s->ptt = true;
		if (atomic_load(&s->ptt_timeout_en) && s->t_ptt_timeout == 0)
			s->t_ptt_timeout = now + (int64_t)atomic_load(&s->ptt_timeout_s) * 1000;
	} else {
		s->ptt = false;
		s->t_ptt_timeout = 0;
		atomic_store(&s->tx_mute, false);
	}

	return 0;
}

//
// Local PTT release by a guard, with a notice
//

static void ptt_guard(struct session *s, const char *why, int64_t now)
{
	if (!s->ptt)
		return;
	if (do_ptt(s, false, now) != 0) {
		s->ptt = false;
		atomic_store(&s->tx_mute, false);
		s->t_ptt_timeout = 0;
	}
	tx_notice(s, why);
}

static void emit_tx(void *ctx, const uint8_t *data, size_t len, float peak, float rms)
{
	struct session *s = ctx;

	(void)peak;
	(void)rms;
	if (s->streams_open)
		audio_stream_send_tx(&s->audio, data, len, clock_mono_ms());
}

static void tx_run(struct session *s, int64_t now)
{
	const int hb = s->prof.ptt_heartbeat_ms;

	if (s->tx == NULL)
		return;

	if (!s->ptt || !s->tx_ready) {
		tx_audio_discard(s->tx);
		return;
	}

	// Timeout switched off while keyed: stop it (wfview ct_pttTimeout)
	if (!atomic_load(&s->ptt_timeout_en))
		s->t_ptt_timeout = 0;
	if (s->t_ptt_timeout != 0 && now >= s->t_ptt_timeout) {
		ptt_guard(s, "PTT timeout", now);
		return;
	}
	if (hb > 0 && now - atomic_load(&s->last_heartbeat) > hb) {
		ptt_guard(s, "PTT released: no heartbeat", now);
		return;
	}
	// Addition 52: three SWR readings in a row at 3:1 or more: PTT released
	if (s->rig.swr_high >= 3) {
		s->rig.swr_high = 0;
		ptt_guard(s, "PTT released: SWR 3:1 or more", now);
		return;
	}

	tx_audio_pump(s->tx, emit_tx, s);
}

//
// Control stream events
//

static int ev_alloc_ports(void *ctx, uint16_t *civ_local, uint16_t *audio_local)
{
	struct session *s = ctx;

	if (s->u_civ.fd < 0 && udp_socket_bind(&s->u_civ, 0) != 0)
		return -1;
	if (s->u_audio.fd < 0 && udp_socket_bind(&s->u_audio, 0) != 0)
		return -1;

	*civ_local = s->u_civ.local_port;
	*audio_local = s->u_audio.local_port;
	return 0;
}

//
// Rig layer events (network thread)
//

static int rig_send(void *ctx, const uint8_t *civ, size_t len)
{
	struct session *s = ctx;

	if (!s->streams_open)
		return -1;
	return civ_stream_send(&s->civ, civ, len, clock_mono_ms());
}

static void rig_changed(void *ctx, uint32_t groups)
{
	struct session *s = ctx;
	int i;

	// The radio has returned to receive, however that happened: stop the
	// PTT timeout (MainController funcTransceiverStatus)
	if (s->rig.st.transmit.valid) {
		const bool tx = s->rig.st.transmit.value != 0;

		if (s->rig_tx_prev && !tx)
			s->t_ptt_timeout = 0;
		s->rig_tx_prev = tx;
	}

	pthread_mutex_lock(&s->lock);
	s->state = s->rig.st;
	if (groups & RADIO_CHG_SCOPE) {
		for (i = 0; i < RADIO_MAX_RX; i++)
			s->rows[i] = s->rig.row[i];
	}
	if (s->rig.edge_seq != s->edge_seq) {
		memcpy(s->edge, s->rig.edge, sizeof(s->edge));
		s->edge_seq = s->rig.edge_seq;
	}
	if (s->rig.mem_seq != s->mem_seq) {
		memcpy(s->mem, s->rig.mem, sizeof(s->mem));
		s->mem_seq = s->rig.mem_seq;
	}
	if (s->rig.bstack_reg_seq != s->bstack_reg_seq) {	/* addition 57 */
		memcpy(s->bstack_reg, s->rig.bstack_reg, sizeof(s->bstack_reg));
		s->bstack_reg_seq = s->rig.bstack_reg_seq;
	}
	if (s->rig.bstack_seq != s->bstack_seq) {
		s->bstack = s->rig.bstack;
		s->bstack_seq = s->rig.bstack_seq;
	}
	pthread_mutex_unlock(&s->lock);

	if (s->hooks.notify != NULL)
		s->hooks.notify(s->hooks.ctx);
}

static void rig_error(void *ctx, const char *msg)
{
	struct session *s = ctx;

	// Hard error on an unknown model (deviation 3): no fallback rig file
	snprintf(s->ctl.status, sizeof(s->ctl.status), "%s", msg);
	set_state(s, SESSION_FAILED, SESSION_REASON_UNKNOWN_MODEL);
	s->stop = 1;
}

static void lanmod_input(struct session *s, const uint8_t *civ, size_t len);

static void on_civ_data(void *ctx, const uint8_t *civ, size_t len)
{
	struct session *s = ctx;

	lanmod_input(s, civ, len);
	if (s->rig_active)
		rig_input(&s->rig, civ, len, clock_mono_ms());

	if (s->hooks.civ_data != NULL)
		s->hooks.civ_data(s->hooks.ctx, civ, len);
}

//
// Audio stream events (network thread): feed the RX pipeline, then the hooks
//

static void on_audio_start(void *ctx)
{
	struct session *s = ctx;

	if (s->hooks.audio_start != NULL)
		s->hooks.audio_start(s->hooks.ctx);
}

static void on_audio_stop(void *ctx)
{
	struct session *s = ctx;

	if (s->hooks.audio_stop != NULL)
		s->hooks.audio_stop(s->hooks.ctx);
}

static void on_audio_data(void *ctx, uint32_t seq, const uint8_t *payload, size_t len)
{
	struct session *s = ctx;
	const int64_t now = clock_mono_ms();

	if (s->arx != NULL)
		audio_rx_push(s->arx, payload, len, now, now);

	if (s->hooks.audio_data != NULL)
		s->hooks.audio_data(s->hooks.ctx, seq, payload, len);
}

static void ev_open_streams(void *ctx, uint16_t civ_port, uint16_t audio_port)
{
	struct session *s = ctx;
	const int64_t now = clock_mono_ms();
	struct udp_io io_civ = { udp_socket_send, clock_day_ms, &s->u_civ };
	struct udp_io io_audio = { udp_socket_send, clock_day_ms, &s->u_audio };
	struct audio_rx_events aev = { on_audio_start, on_audio_stop, on_audio_data, s };

	if (udp_socket_connect(&s->u_civ, s->peer_ip, civ_port) != 0 ||
			udp_socket_connect(&s->u_audio, s->peer_ip, audio_port) != 0) {
		set_state(s, SESSION_FAILED, SESSION_REASON_SOCKET);
		s->stop = 1;
		return;
	}

	civ_stream_init(&s->civ, &io_civ, udp_stream_endpoint_id(s->u_civ.local_ip, s->u_civ.local_port),
			on_civ_data, s, now);
	audio_stream_init(&s->audio, &io_audio,
			udp_stream_endpoint_id(s->u_audio.local_ip, s->u_audio.local_port),
			&aev, s->prof.rx_latency, now);
	// Codec as finally negotiated (Opus may have been forced to LPCM16 at login)
	if (s->arx != NULL &&
			audio_rx_configure(s->arx, s->ctl.cfg.rx_codec, s->prof.rx_sample, s->prof.rx_latency) != 0) {
		snprintf(s->ctl.status, sizeof(s->ctl.status), "Unsupported RX codec 0x%02x", s->ctl.cfg.rx_codec);
	}

	// TX path: only when the radio announced TX (tx_sample forced to 0 at
	// login otherwise) and a capture device is configured
	s->tx_ready = false;
	if (s->tx != NULL && s->ctl.cfg.tx_sample != 0 && s->ctl.cfg.tx_codec != 0) {
		if (tx_audio_configure(s->tx, s->ctl.cfg.tx_codec, s->ctl.cfg.tx_sample) == 0)
			s->tx_ready = true;
		else
			snprintf(s->ctl.status, sizeof(s->ctl.status), "Unsupported TX codec 0x%02x at %u Hz",
					s->ctl.cfg.tx_codec, (unsigned int)s->ctl.cfg.tx_sample);
	}

	s->streams_open = true;
	s->t_streams_open = now;

	// Rig layer: Transceiver ID broadcast first, rig file from the announced model
	{
		const struct rig_events rev = { rig_send, rig_changed, rig_error, s };

		rig_init(&s->rig, s->prof.rig_dir, s->ctl.baudrate, s->prof.poll_ms, &rev, now);

		// The CI-V address the rig gave at login: the ID query goes there, not to all
		// (00). The IC-7851 often left the broadcast unanswered, after a power on above
		// all: no rig file came and the app waited for ever (2026-11-15; x6100_trx had
		// added a query of its own to that address, 2026-11-12)
		if (s->ctl.civ_id != 0x00)
			s->rig.civ_addr = s->ctl.civ_id;

		s->rig_active = true;
	}
	set_state(s, SESSION_CONNECTED, SESSION_REASON_NONE);
}

static void ev_close_streams(void *ctx)
{
	struct session *s = ctx;
	const int64_t now = clock_mono_ms();

	if (!s->streams_open)
		return;

	if (s->ptt) {
		s->ptt = false;
		atomic_store(&s->tx_mute, false);
		s->t_ptt_timeout = 0;
		tx_notice(s, "PTT released: streams closed");
	}
	s->tx_ready = false;
	if (s->tx != NULL)
		tx_audio_stop(s->tx);

	audio_stream_close(&s->audio);
	civ_stream_close(&s->civ, now);
	if (s->arx != NULL)
		audio_rx_stop(s->arx);
	s->rig_active = false;
	s->streams_open = false;
	update_info(s);
}

static void ev_status(void *ctx, const char *msg)
{
	struct session *s = ctx;

	(void)msg;
	update_info(s);
	notify(s);
}

static void ev_error(void *ctx, enum control_reason reason, const char *msg)
{
	struct session *s = ctx;

	// Into the control status, which update_info() copies to the snapshot
	snprintf(s->ctl.status, sizeof(s->ctl.status), "%s", msg);

	switch (reason) {
	case CTL_REASON_AUTH:
		set_state(s, SESSION_FAILED, SESSION_REASON_AUTH);
		s->stop = 1;
		break;
	case CTL_REASON_CONN_FAILED:
		set_state(s, SESSION_FAILED, SESSION_REASON_CONN_FAILED);
		break;
	case CTL_REASON_RADIO_GONE:
		set_state(s, SESSION_RADIO_GONE, SESSION_REASON_NONE);
		break;
	case CTL_REASON_IN_USE:
	case CTL_REASON_NONE:
		notify(s);
		break;
	}
}

static uint16_t ev_rand16(void *ctx)
{
	struct session *s = ctx;

	s->rand_state = s->rand_state * 1103515245u + 12345u;
	return (uint16_t)(s->rand_state >> 8);
}

//
// Link lost: the rig closed a stream, or control (once heard) or CI-V (once open) silent
// for C_LINK_LOSS_MS. Audio alone does not keep the link: the IC-7851 dropped control
// and CI-V (LAN indication off, no scope) and went on sending audio (2026-11-15)
//

static bool link_lost(struct session *s, int64_t now)
{
	static const char *const C_STREAM[] = { "control", "CI-V", "audio" };
	const int64_t ctl = s->ctl.s.last_rx;
	const char *what = NULL;

	if (s->peer_closed != 0) {
		snprintf(s->ctl.status, sizeof(s->ctl.status), "Radio closed the %s stream",
				C_STREAM[s->peer_closed - 1]);
		return true;
	}

	// Transmitting (ours or the rig's): the rig may pause the RX audio, so the audio check
	// waits until C_AUDIO_LOSS_MS after it
	if (s->ptt || (s->rig.st.transmit.valid && s->rig.st.transmit.value != 0))
		s->t_tx_last = now;

	if (ctl != 0 && now - ctl > C_LINK_LOSS_MS)
		what = "control";
	else if (s->streams_open && now - (s->civ.s.last_rx > s->t_streams_open ?
			s->civ.s.last_rx : s->t_streams_open) > C_LINK_LOSS_MS)
		what = "CI-V";
	// No audio data for C_AUDIO_LOSS_MS while control and CI-V run (2026-11-18: now and then
	// no audio on every rig, a new connect brought it back): with the rig file in (a rig in
	// standby sends none), not around TX. Addition 28 (2026-11-29): only once audio came at
	// all: a server that sends none (wfserver on an X6100 without audio) lost the link
	// every 5 s
	else if (s->streams_open && s->arx != NULL && s->rig_active && s->rig.st.rig_valid &&
			s->audio.packets_rx > 0 &&
			now - s->t_tx_last > C_AUDIO_LOSS_MS &&
			now - (s->audio.last_audio > s->t_streams_open ? s->audio.last_audio : s->t_streams_open) >
			C_AUDIO_LOSS_MS)
		what = "audio";

	if (what == NULL)
		return false;

	snprintf(s->ctl.status, sizeof(s->ctl.status), "No %s from the radio", what);
	return true;
}

//
// --trace: the network side of a disconnect (2026-12-12: an IC-7851 held a session until
// its time-out after a profile switch; what went out and what came back), as "net:" lines
static void net_trace(struct session *s, const char *fmt, ...)
{
	va_list ap;

	if (!atomic_load(&s->trace))
		return;
	fputs("net: ", stderr);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	fflush(stderr);
}

// After control_shutdown: up to C_LINGER_MS before the sockets close, so the rig can ask
// for a lost close / token remove again (its retransmit requests are answered from the
// stream's TX buffer) and the disconnect goes out C_BYE_REPEATS times on each stream.
// Sending it all once and closing at once left the IC-7851 holding the session for
// some 90 s, until its own timeout (2026-11-15). Ends early when the rig closes control
//

static int linger_stream(struct udp_socket *u, struct udp_stream *st, int64_t now, bool *closed)
{
	uint8_t buf[PROTO_MAX_PACKET];
	ssize_t n;
	int got = 0;

	while ((n = udp_socket_recv(u, buf, sizeof(buf))) > 0) {
		got++;
		if ((udp_stream_receive(st, buf, (size_t)n, now) & UDP_EV_DISCONNECT) != 0 &&
				st->kind == UDP_STREAM_CONTROL)
			*closed = true;
	}
	return got;
}

static void linger(struct session *s, bool had_streams)
{
	int64_t now = clock_mono_ms();
	const int64_t start = now;
	const int64_t end = now + C_LINGER_MS;
	int64_t next = now + C_BYE_PERIOD_MS;
	int repeats = C_BYE_REPEATS - 1;	/* the first went out with the shutdown */
	bool closed = false;
	int rx_ctl = 0;
	int rx_civ = 0;
	int rx_audio = 0;
	const uint32_t re0 = s->ctl.s.stats.retransmitted + s->civ.s.stats.retransmitted;

	while (!closed && now < end) {
		struct pollfd pfd[3];
		nfds_t n = 0;
		const int64_t until = repeats > 0 && next < end ? next : end;

		pfd[n].fd = s->u_ctl.fd;
		pfd[n++].events = POLLIN;
		if (had_streams) {
			pfd[n].fd = s->u_civ.fd;
			pfd[n++].events = POLLIN;
			pfd[n].fd = s->u_audio.fd;
			pfd[n++].events = POLLIN;
		}
		if (poll(pfd, n, (int)(until - now)) < 0 && errno != EINTR)
			break;

		now = clock_mono_ms();
		rx_ctl += linger_stream(&s->u_ctl, &s->ctl.s, now, &closed);
		if (had_streams) {
			rx_civ += linger_stream(&s->u_civ, &s->civ.s, now, &closed);
			rx_audio += linger_stream(&s->u_audio, &s->audio.s, now, &closed);
		}

		if (repeats > 0 && now >= next) {
			if (had_streams) {
				udp_stream_send_control(&s->civ.s, false, PROTO_TYPE_DISCONNECT, 0, now);
				udp_stream_send_control(&s->audio.s, false, PROTO_TYPE_DISCONNECT, 0, now);
			}
			udp_stream_send_control(&s->ctl.s, false, PROTO_TYPE_DISCONNECT, 0, now);
			repeats--;
			next = now + C_BYE_PERIOD_MS;
		}
	}
	net_trace(s, "linger %d ms, %s; from the rig: control %d, CI-V %d, audio %d datagrams; %u resent on its "
		"request; disconnect sent %d times", (int)(now - start), closed ? "the rig closed control" :
		"ended without the rig's disconnect", rx_ctl, rx_civ, rx_audio,
		(unsigned int)(s->ctl.s.stats.retransmitted + s->civ.s.stats.retransmitted - re0), C_BYE_REPEATS - repeats);
}

//
// The rig's DATA OFF MOD and DATA1 MOD inputs to LAN while connected (prof.lan_mod,
// 2026-11-15; as x6100_trx tools/x6100_remote.c lanmod_*, which does it for
// --remote-tx-dummy; DATA1 MOD 2026-12-06, as SDR9700 does: the data modes, USB-D for
// FT8, take DATA1's input). Once the rig file is in, each in turn: asked, set to the rig
// file's LAN input when it is not already, the old value sent back before the
// disconnect. Own frames: the rig layer encodes no value of this kind. Without the
// command or a LAN input (IC-705: WLAN) in the rig file nothing is done for it. A rig
// left on MIC took hardly any LAN audio: about 10 W of 200 on speech from the app
// (2026-11-15)
//

static const char *const C_LM_TYPES[2] = { "Data Off Mod Input", "DATA1 Mod Input" };
static const char *const C_LM_NAMES[2] = { "DATA OFF MOD", "DATA1 MOD" };
#define C_LM_TRIES	3
#define C_LM_ASK_MS	1500
#define C_LM_BACK_MS	300	/* the old values on their way before the shutdown */
#define C_LAST_GAP_MS	25	/* between the last sets, as rig_tick paces them */

enum { LM_IDLE, LM_ASKED, LM_SET, LM_DONE };

static void drain(struct session *s, struct udp_socket *u, int which, int64_t now);
static void flush_civq(struct session *s, int64_t now);

// Network thread: the answer to the ask is FE FE E1 <rig> <command> <value> FD; a packet
// may hold more than one frame
static void lanmod_input(struct session *s, const uint8_t *civ, size_t len)
{
	struct lanmod_slot *l;
	size_t n;
	size_t a;

	if (s->lm_cur < 0 || s->lm_cur > 1)
		return;
	l = &s->lm[s->lm_cur];
	n = l->cmd_n;
	if (n == 0 || l->state != LM_ASKED)
		return;

	for (a = 0; a + 1 < len; a++) {
		const uint8_t *f;
		size_t e;

		if (civ[a] != 0xfe || civ[a + 1] != 0xfe)
			continue;
		for (e = a + 2; e < len && civ[e] != 0xfd; e++)
			;
		if (e >= len)
			return;

		f = civ + a;
		if (e - a + 1 == 6 + n && f[2] == RIG_CONTROLLER_ADDR && memcmp(f + 4, l->cmd, n) == 0)
			atomic_store(&l->seen, (f[4 + n] >> 4) * 10 + (f[4 + n] & 0x0f));	/* BCD */
		a = e;
	}
}

// The ask (value < 0) or the set (one BCD byte), to the address from the login
static int lanmod_send(struct session *s, const struct lanmod_slot *l, int value)
{
	uint8_t f[20];
	size_t n = 0;

	if (s->ctl.civ_id == 0x00 || value > 99 || l->cmd_n + 6 > sizeof(f))
		return -1;

	f[n++] = 0xfe;
	f[n++] = 0xfe;
	f[n++] = s->ctl.civ_id;
	f[n++] = RIG_CONTROLLER_ADDR;
	memcpy(f + n, l->cmd, l->cmd_n);
	n += l->cmd_n;
	if (value >= 0)
		f[n++] = (uint8_t)((value / 10) << 4 | value % 10);
	f[n++] = 0xfd;
	return session_civ_send(s, f, n);
}

static const char *lanmod_name(const struct rig_def *def, int reg)
{
	size_t i;

	for (i = 0; i < def->n_inputs; i++)
		if (def->inputs[i].reg == reg)
			return def->inputs[i].name;
	return "?";
}

// The rig file's LAN input (WLAN on the IC-705), -1 none
static int lanmod_lan_reg(const struct rig_def *def)
{
	size_t i;

	for (i = 0; i < def->n_inputs; i++)
		if (strcmp(def->inputs[i].name, "LAN") == 0 || strcmp(def->inputs[i].name, "WLAN") == 0)
			return def->inputs[i].reg;
	return -1;
}

// One slot: to LM_ASKED with its command, or LM_DONE when the rig has none
static void lanmod_start(struct session *s, const struct rig_def *def, int i)
{
	struct lanmod_slot *l = &s->lm[i];
	const struct rig_cmd *c = rigfile_cmd(def, C_LM_TYPES[i]);

	if (c == NULL || !c->get || !c->set || s->lm_reg < 0 || c->n == 0 || c->n > sizeof(l->cmd)) {
		l->state = LM_DONE;	/* nothing to set on this rig */
		return;
	}
	memcpy(l->cmd, c->bytes, c->n);
	l->cmd_n = c->n;
	atomic_store(&l->seen, -1);
	l->tries = 0;
	l->ask_ms = 0;
	l->state = LM_ASKED;
}

static void lanmod_poll(struct session *s, int64_t now)
{
	const struct rig_def *def;
	struct lanmod_slot *l;
	char msg[64];
	int v;

	if (!s->prof.lan_mod || s->lm_cur > 1 || (def = session_rig_def(s)) == NULL)
		return;

	l = &s->lm[s->lm_cur];
	if (l->state == LM_IDLE) {
		if (s->lm_cur == 0)
			s->lm_reg = lanmod_lan_reg(def);
		lanmod_start(s, def, s->lm_cur);
	}
	if (l->state == LM_SET || l->state == LM_DONE) {
		s->lm_cur++;	/* the next input, or all done */
		return;
	}

	if ((v = atomic_load(&l->seen)) >= 0) {
		l->old = v;
		if (v == s->lm_reg) {
			l->state = LM_DONE;
		} else if (lanmod_send(s, l, s->lm_reg) == 0) {
			snprintf(msg, sizeof(msg), "%s %s -> %s (back at the disconnect)", C_LM_NAMES[s->lm_cur],
					lanmod_name(def, v), lanmod_name(def, s->lm_reg));
			tx_notice(s, msg);
			l->state = LM_SET;
		} else {
			snprintf(msg, sizeof(msg), "%s could not be set to LAN", C_LM_NAMES[s->lm_cur]);
			tx_notice(s, msg);
			l->state = LM_DONE;
		}
		return;
	}

	if (now - l->ask_ms >= C_LM_ASK_MS) {
		if (l->tries++ >= C_LM_TRIES) {
			snprintf(msg, sizeof(msg), "%s: no answer, left as it is", C_LM_NAMES[s->lm_cur]);
			tx_notice(s, msg);
			l->state = LM_DONE;
			return;
		}
		lanmod_send(s, l, -1);
		l->ask_ms = now;
	}
}

// The link kept running a moment, so the last sets get there (retransmits answered)
static void last_sets_go(struct session *s)
{
	int64_t now = clock_mono_ms();
	const int64_t end = now + C_LM_BACK_MS;

	while (now < end) {
		struct pollfd pfd[2] = { { s->u_ctl.fd, POLLIN, 0 }, { s->u_civ.fd, POLLIN, 0 } };

		if (poll(pfd, 2, (int)(end - now)) < 0 && errno != EINTR)
			break;
		now = clock_mono_ms();
		drain(s, &s->u_ctl, 0, now);
		drain(s, &s->u_civ, 1, now);
		control_tick(&s->ctl, now);
		civ_stream_tick(&s->civ, now);
	}
}

// Before the shutdown, with the streams still open: what the host asked for (addition 95),
// then the rig's own mod inputs back
static void last_sets(struct session *s)
{
	bool sent = false;

	if (!s->streams_open)
		return;
	if (s->rig_active) {
		struct ctl_cmd local[C_END_QUEUE];
		size_t n;

		pthread_mutex_lock(&s->lock);
		n = s->endq_n;
		memcpy(local, s->endq, n * sizeof(local[0]));
		s->endq_n = 0;
		pthread_mutex_unlock(&s->lock);
		rig_sets_only(&s->rig);
		for (size_t i = 0; i < n; i++) {
			if (local[i].op == SESSION_CTL_MODE)
				rig_set_mode(&s->rig, local[i].vfo, local[i].a, local[i].b, local[i].c);
			else
				rig_set_value(&s->rig, local[i].name, local[i].vfo, local[i].a);
		}
		while (rig_set_now(&s->rig)) {
			sent = true;
			poll(NULL, 0, C_LAST_GAP_MS);
		}
	}
	for (int i = 0; i < 2; i++) {
		if (s->lm[i].state != LM_SET)
			continue;
		s->lm[i].state = LM_DONE;
		if (lanmod_send(s, &s->lm[i], s->lm[i].old) == 0)
			sent = true;
	}
	if (!sent)
		return;
	flush_civq(s, clock_mono_ms());
	last_sets_go(s);
}

//
// Datagram dispatch
//

static void drain(struct session *s, struct udp_socket *u, int which, int64_t now)
{
	uint8_t buf[PROTO_MAX_PACKET];
	ssize_t n;

	while ((n = udp_socket_recv(u, buf, sizeof(buf))) > 0) {
		// The rig closed a stream (a bare control packet, type disconnect)
		if (n == PROTO_CONTROL_SIZE && proto_get_le16(buf + PROTO_OFF_TYPE) == PROTO_TYPE_DISCONNECT &&
				s->peer_closed == 0)
			s->peer_closed = 1 + which;

		if (which == 0)
			control_receive(&s->ctl, buf, (size_t)n, now);
		else if (which == 1 && s->streams_open)
			civ_stream_receive(&s->civ, buf, (size_t)n, now);
		else if (which == 2 && s->streams_open)
			audio_stream_receive(&s->audio, buf, (size_t)n, now);

		if (s->stop)
			break;
	}
}

//
// Send queued CI-V (network thread)
//

// Addition 31: the frames of our own (a rig file command without a value, power on / off,
// DATA OFF MOD) in the CI-V trace too, as the rig layer writes its own ("civ > ...")
static void trace_civ(struct session *s, const uint8_t *f, size_t n)
{
	if (!atomic_load(&s->trace))
		return;
	fputs("civ >", stderr);
	for (size_t i = 0; i < n; i++)
		fprintf(stderr, " %02x", f[i]);
	fputc('\n', stderr);
	fflush(stderr);
}

static void flush_civq(struct session *s, int64_t now)
{
	uint8_t local[C_CIV_QUEUE];
	size_t len;
	size_t off = 0;

	pthread_mutex_lock(&s->lock);
	len = s->civq_len;
	memcpy(local, s->civq, len);
	s->civq_len = 0;
	pthread_mutex_unlock(&s->lock);

	while (off + 2 <= len) {
		const size_t n = (size_t)local[off] | ((size_t)local[off + 1] << 8);

		off += 2;
		if (s->streams_open) {
			civ_stream_send(&s->civ, local + off, n, now);
			trace_civ(s, local + off, n);
		}
		off += n;
	}
}

//
// Run queued controls (network thread)
//

// Addition 18 / 19: a memory channel operation on the network thread
static int mem_op(struct rig *r, int channel, int op)
{
	switch (op) {
	case 0:
		return rig_read_memory(r, channel);
	case 1:
		return rig_select_memory(r, channel);
	case 2:
	{
		// What the rig is on, as a record (2026-12-12: in DR, MW wrote the VFO); MW when
		// no channel is read to lay the record on, or the rig file cannot say how
		const int rc = rig_write_memory_current(r, channel);
		int rc2;

		if (rc != RIG_ERR_UNSUPPORTED)
			return rc;	/* the record write reads the channel back */
		if ((rc2 = rig_memory_action(r, channel, "Memory Write")) != 0)
			return rc2;
		return rig_read_memory(r, channel);	/* MW: read back here */
	}
	case 3:
		return rig_memory_action(r, channel, "Memory to VFO");
	case 4:
		return rig_memory_action(r, channel, "Memory Clear");
	default:
		return RIG_ERR_RANGE;
	}
}

static void flush_ctl(struct session *s)
{
	struct ctl_cmd local[C_CTL_QUEUE];
	size_t n;
	size_t i;

	pthread_mutex_lock(&s->lock);
	n = s->ctlq_n;
	memcpy(local, s->ctlq, n * sizeof(local[0]));
	s->ctlq_n = 0;
	pthread_mutex_unlock(&s->lock);

	for (i = 0; i < n; i++) {
		const struct ctl_cmd *c = &local[i];
		int rc = RIG_ERR_NO_CAPS;

		if (c->op == SESSION_CTL_PTT) {
			rc = do_ptt(s, c->a != 0, clock_mono_ms());
		} else if (c->op == SESSION_CTL_CAPTURE_LOST) {
			ptt_guard(s, "PTT released: capture lost", clock_mono_ms());
			rc = 0;
		} else if (s->rig_active) {
			switch (c->op) {
			case SESSION_CTL_FREQ:
				rc = rig_set_freq(&s->rig, c->vfo, c->u);
				break;
			case SESSION_CTL_TUNE:
				rc = rig_tune(&s->rig, c->vfo, c->a, (uint32_t)c->u);
				break;
			case SESSION_CTL_RX_FREQ:
				rc = rig_set_rx_freq(&s->rig, c->vfo, c->u);
				break;
			case SESSION_CTL_RX_TUNE:
				rc = rig_tune_rx(&s->rig, c->vfo, c->a, (uint32_t)c->u);
				break;
			case SESSION_CTL_MODE:
				rc = rig_set_mode(&s->rig, c->vfo, c->a, c->b, c->c);
				break;
			case SESSION_CTL_CW:
				rc = c->a != 0 ? rig_stop_cw(&s->rig) : rig_send_cw(&s->rig, c->name);
				break;
			case SESSION_CTL_MEM:
				rc = mem_op(&s->rig, c->a, c->b);
				break;
			case SESSION_CTL_EDGE:
				rc = c->vfo != 0 ? rig_set_fixed_edge(&s->rig, c->a, c->b, c->u, (uint64_t)c->c) :
					rig_read_fixed_edge(&s->rig, c->a, c->b);
				break;
			case SESSION_CTL_BSTACK_APPLY: {
				struct radio_band_stack bs;

				memset(&bs, 0, sizeof(bs));
				bs.valid = true;
				bs.tone_valid = (c->a & 0x100) != 0;
				bs.tone_mode = c->a & 0xff;
				bs.dup_valid = (c->a & 0x200) != 0;
				bs.duplex = (c->a >> 12) & 0x0f;
				bs.tone_tenths = c->b;
				bs.tsql_tenths = c->c;
				bs.offset_hz = (uint32_t)c->u;
				rc = rig_band_stack_apply(&s->rig, c->vfo, &bs);
				break;
			}
			case SESSION_CTL_DV_TX: {
				char f[3][9];

				for (int k = 0; k < 3; k++) {
					memcpy(f[k], c->name + k * 8, 8);
					f[k][8] = '\0';
				}
				rc = rig_set_dv_tx(&s->rig, f[0], f[1], f[2]);
				break;
			}
			case SESSION_CTL_MEM_RAW:
				rc = rig_write_memory_raw(&s->rig, c->a, c->blob, c->blob_n);
				break;
			case SESSION_CTL_MEM_NAME:
				rc = rig_write_memory_name(&s->rig, c->a, c->name);
				break;
			case SESSION_CTL_MEM_EDIT: {
				struct radio_mem_edit e;

				memcpy(&e, c->blob, sizeof(e));
				rc = rig_write_memory_edit(&s->rig, c->a, &e);
				break;
			}
			case SESSION_CTL_MEM_GROUP:
				rc = rig_memory_group_step(&s->rig, c->a);
				break;
			case SESSION_CTL_BSTACK:
				rc = c->b >= 1 ? rig_read_band_stack_reg(&s->rig, c->a, c->b) : rig_read_band_stack(&s->rig, c->a);
				break;
			case SESSION_CTL_VALUE:
				rc = rig_set_value(&s->rig, c->name, c->vfo, c->a);
				break;
			case SESSION_CTL_SPAN:
				rc = rig_set_span(&s->rig, c->vfo, (uint32_t)c->u);
				break;
			case SESSION_CTL_GET:
				rc = rig_get(&s->rig, c->name, c->vfo);
				break;
			case SESSION_CTL_ATU_TUNE:
				// MainController::tuneNow(): Tuner/ATU Status 2, Immediate, unique
				rc = rig_set_value(&s->rig, "Tuner/ATU Status", 0, 2);
				break;
			case SESSION_CTL_PTT:
			case SESSION_CTL_CAPTURE_LOST:
				break;
			}
		}

		if (rc != 0) {
			pthread_mutex_lock(&s->lock);
			s->info.ctl_rejected++;
			s->info.ctl_last_error = rc;
			pthread_mutex_unlock(&s->lock);
		}
	}
}

static int64_t min_deadline(int64_t a, int64_t b)
{
	if (a == 0)
		return b;
	if (b == 0)
		return a;
	return a < b ? a : b;
}

//
// Addition 93 (2026-12-25): the server's address, and an optional second one tried when
// the first gives nothing. For a router without hairpin NAT (Cisco C1100): the public
// address works from outside, only the internal one works on the local network. An
// address that does not resolve, or from which nothing at all came in C_ALT_MS, makes
// room for the other, in turn until one answers; then it stays (heard)
//

#define C_ALT_MS	3000	/* are-you-there goes out every 0.5 s: six unanswered */

// "host" or "host:port" into its parts; the control port where none is given
static int target_set(struct target *t, const char *addr, uint16_t port)
{
	const char *colon = strrchr(addr, ':');
	size_t n = colon != NULL ? (size_t)(colon - addr) : strlen(addr);

	memset(t, 0, sizeof(*t));
	t->port = port;
	if (n == 0 || n >= sizeof(t->host))
		return -1;
	memcpy(t->host, addr, n);
	if (colon != NULL) {
		char *end;
		const long v = strtol(colon + 1, &end, 10);

		if (end == colon + 1 || *end != '\0' || v < 1 || v > 65535)
			return -1;
		t->port = (uint16_t)v;
	}
	return 0;
}

// The control socket on address k, a new one each time: the rig sees a new client. The
// one in use stays when it cannot be opened
static enum session_reason target_open(struct session *s, int k)
{
	struct target *t = &s->target[k];
	struct udp_socket u;

	if (t->ip == 0 && udp_resolve_ipv4(t->host, &t->ip) != 0) {
		t->ip = 0;
		return SESSION_REASON_RESOLVE;
	}
	if (udp_socket_bind(&u, 0) != 0)
		return SESSION_REASON_SOCKET;
	if (udp_socket_connect(&u, t->ip, t->port) != 0) {
		udp_socket_close(&u);
		return SESSION_REASON_SOCKET;
	}
	udp_socket_close(&s->u_ctl);
	s->u_ctl = u;
	s->peer_ip = t->ip;
	s->target_cur = k;
	pthread_mutex_lock(&s->lock);
	s->info.host_alt = k == 1;
	pthread_mutex_unlock(&s->lock);
	return SESSION_REASON_NONE;
}

static void *net_thread(void *arg)
{
	struct session *s = arg;
	const struct udp_io io_ctl = { udp_socket_send, clock_day_ms, &s->u_ctl };
	const struct control_events cev = {
		ev_alloc_ports, ev_open_streams, ev_close_streams, ev_status, ev_error, ev_rand16, s
	};
	struct control_cfg cfg;
	int64_t now;

	set_state(s, SESSION_RESOLVING, SESSION_REASON_NONE);
	snprintf(s->target[0].host, sizeof(s->target[0].host), "%s", s->prof.host);
	s->target[0].port = s->prof.port_control;
	s->n_target = 1;
	if (s->prof.host_alt[0] != '\0') {
		if (target_set(&s->target[1], s->prof.host_alt, s->prof.port_control) == 0)
			s->n_target = 2;
		else
			net_trace(s, "second address \"%s\" is no host or host:port, not used", s->prof.host_alt);
	}
	{
		enum session_reason why = target_open(s, 0);

		// The first one's reason counts when neither can be opened
		if (why != SESSION_REASON_NONE && s->n_target > 1 && !s->stop && target_open(s, 1) == SESSION_REASON_NONE)
			why = SESSION_REASON_NONE;
		if (why != SESSION_REASON_NONE) {
			set_state(s, SESSION_FAILED, why);
			return NULL;
		}
	}

	memset(&cfg, 0, sizeof(cfg));
	memcpy(cfg.username, s->prof.username, sizeof(cfg.username));
	memcpy(cfg.password, s->prof.password, sizeof(cfg.password));
	memcpy(cfg.client_name, s->prof.client_name, sizeof(cfg.client_name));
	cfg.rx_codec = s->prof.rx_codec;
	cfg.tx_codec = s->prof.tx_codec;
	cfg.rx_sample = s->prof.rx_sample;
	cfg.tx_sample = s->prof.tx_sample;
	cfg.tx_latency = s->prof.tx_latency;

	now = clock_mono_ms();
	s->rand_state = (unsigned int)now ^ (unsigned int)getpid();
	control_init(&s->ctl, &cfg, &io_ctl, &cev,
			udp_stream_endpoint_id(s->u_ctl.local_ip, s->u_ctl.local_port), now);
	s->t_target = now;
	if (s->prof.host_alt[0] != '\0' && s->n_target < 2)
		snprintf(s->ctl.status, sizeof(s->ctl.status), "Second address not valid: %.48s", s->prof.host_alt);
	else if (s->target_cur == 1)
		snprintf(s->ctl.status, sizeof(s->ctl.status), "%.40s: not found or no route, trying %.40s", s->target[0].host,
				s->target[1].host);
	set_state(s, SESSION_CONNECTING, SESSION_REASON_NONE);

	while (!s->stop) {
		struct pollfd pfd[4];
		int64_t deadline;
		int timeout;
		nfds_t n = 0;

		now = clock_mono_ms();
		deadline = control_next_deadline(&s->ctl);
		if (s->streams_open) {
			deadline = min_deadline(deadline, civ_stream_next_deadline(&s->civ));
			deadline = min_deadline(deadline, audio_stream_next_deadline(&s->audio));
			if (s->rig_active)
				deadline = min_deadline(deadline, rig_next_deadline(&s->rig));
		}
		timeout = C_POLL_MAX_MS;
		if (deadline != 0) {
			const int64_t d = deadline - now;

			timeout = d < 0 ? 0 : (d > C_POLL_MAX_MS ? C_POLL_MAX_MS : (int)d);
		}
		// Keyed: pick up captured audio every 10 ms (20 ms blocks)
		if (s->ptt && timeout > C_TX_POLL_MS)
			timeout = C_TX_POLL_MS;

		pfd[n].fd = s->wake[0];
		pfd[n++].events = POLLIN;
		pfd[n].fd = s->u_ctl.fd;
		pfd[n++].events = POLLIN;
		if (s->streams_open) {
			pfd[n].fd = s->u_civ.fd;
			pfd[n++].events = POLLIN;
			pfd[n].fd = s->u_audio.fd;
			pfd[n++].events = POLLIN;
		}

		if (poll(pfd, n, timeout) < 0 && errno != EINTR)
			break;

		now = clock_mono_ms();

		if (pfd[0].revents & POLLIN) {
			uint8_t junk[64];

			if (read(s->wake[0], junk, sizeof(junk)) < 0 && errno != EAGAIN) {
				// Wake pipe broken: nothing sensible left to do
				break;
			}
		}

		drain(s, &s->u_ctl, 0, now);
		if (s->streams_open && !s->stop) {
			drain(s, &s->u_civ, 1, now);
			drain(s, &s->u_audio, 2, now);
		}
		if (s->stop)
			break;

		// Addition 93: nothing from this address: the other one
		if (s->ctl.s.last_rx != 0)
			s->heard = true;
		if (s->n_target > 1 && !s->heard && now - s->t_target >= C_ALT_MS) {
			const int from = s->target_cur;

			if (target_open(s, 1 - from) == SESSION_REASON_NONE) {
				now = clock_mono_ms();	/* the name may have taken a while */
				control_init(&s->ctl, &cfg, &io_ctl, &cev,
						udp_stream_endpoint_id(s->u_ctl.local_ip, s->u_ctl.local_port), now);
				snprintf(s->ctl.status, sizeof(s->ctl.status), "No answer from %.48s, trying %.48s",
						s->target[from].host, s->target[1 - from].host);
				update_info(s);
				notify(s);
			}
			s->t_target = clock_mono_ms();
			continue;
		}

		flush_civq(s, now);
		flush_ctl(s);
		if (s->streams_open)
			tx_run(s, now);

		control_tick(&s->ctl, now);
		if (s->streams_open) {
			civ_stream_tick(&s->civ, now);
			audio_stream_tick(&s->audio, now);
			// Addition 38: switched off by us: the rig layer from the start, as at connect
			// (no rig file, the ID asked again until the rig is on and answers). Its stale
			// rig file made the audio check end the link 5 s after the rig went to standby
			if (s->rig_active && atomic_exchange(&s->power_off, false)) {
				const struct rig_events rev = { rig_send, rig_changed, rig_error, s };
				const uint8_t addr = s->rig.civ_addr;

				rig_init(&s->rig, s->prof.rig_dir, s->ctl.baudrate, s->prof.poll_ms, &rev, now);
				s->rig.civ_addr = addr;
				rig_changed(s, RADIO_CHG_RIG | RADIO_CHG_FREQ | RADIO_CHG_MODE | RADIO_CHG_METER |
					RADIO_CHG_LEVELS | RADIO_CHG_FLAGS);
			}
			if (s->rig_active) {
				rig_set_band_exchange(&s->rig, atomic_load(&s->band_exchange));
				rig_set_scope_data(&s->rig, atomic_load(&s->scope_data));
				rig_set_trace(&s->rig, atomic_load(&s->trace) ? stderr : NULL);
				rig_tick(&s->rig, now);
				lanmod_poll(s, now);
			}
		}

		// "Busy" without another client: our old session still closing on the rig (a
		// reconnect within about 1 s, IC-7851, 2026-11-15). The rig gives its connection
		// info only after a login, so: log out as at a disconnect, wait, log in again
		if (s->ctl.busy_self && !s->streams_open) {
			if (s->busy_retries < C_BUSY_RETRIES) {
				const int64_t t0 = now;
				struct pollfd w = { s->wake[0], POLLIN, 0 };

				s->busy_retries++;
				control_shutdown(&s->ctl, now);
				linger(s, false);
				now = clock_mono_ms();
				// The gap at the least; a wake (disconnect) ends it
				if (now - t0 < C_BUSY_GAP_MS && poll(&w, 1, (int)(C_BUSY_GAP_MS - (now - t0))) < 0 &&
						errno != EINTR)
					break;
				if (s->stop)
					break;

				now = clock_mono_ms();
				control_init(&s->ctl, &cfg, &io_ctl, &cev,
						udp_stream_endpoint_id(s->u_ctl.local_ip, s->u_ctl.local_port), now);
				snprintf(s->ctl.status, sizeof(s->ctl.status), "Radio busy (old session), login again %d/%d",
						s->busy_retries, C_BUSY_RETRIES);
				update_info(s);
				notify(s);
				continue;
			}

			s->ctl.busy_self = false;
			snprintf(s->ctl.status, sizeof(s->ctl.status), "Radio busy (old session) after %d logins, waiting",
					C_BUSY_RETRIES);
		}

		if (link_lost(s, now)) {
			// Link loss guard: PTT off locally (nothing reaches the server)
			if (s->ptt) {
				s->ptt = false;
				atomic_store(&s->tx_mute, false);
				s->t_ptt_timeout = 0;
				tx_notice(s, "PTT released: link lost");
			}
			set_state(s, SESSION_LOST, SESSION_REASON_LINK_LOST);
			break;
		}

		update_info(s);
	}

	// Leaving while keyed (disconnect, failure): PTT off straight to the rig
	if (s->ptt && s->streams_open && s->rig_active) {
		if (rig_ptt_off_now(&s->rig) == 0)
			tx_notice(s, "PTT released: disconnect");
		s->ptt = false;
		atomic_store(&s->tx_mute, false);
	}

	// What the host puts back (addition 95) and the rig's own DATA OFF MOD, while the link is up
	last_sets(s);

	{
		const bool had_streams = s->streams_open;
		const bool logged_in = s->ctl.authenticated;

		control_shutdown(&s->ctl, clock_mono_ms());
		net_trace(s, "shutdown: %s%stoken %s, control disconnect", had_streams ? "CI-V close and disconnect, " : "",
			had_streams ? "audio disconnect, " : "", logged_in ? "removed" : "none (not logged in)");
		// Linger only when the rig was heard and has not closed control itself
		if (s->ctl.s.last_rx != 0 && s->peer_closed != 1)
			linger(s, had_streams);
		else
			net_trace(s, "no linger: %s", s->ctl.s.last_rx == 0 ? "the rig never answered" :
				"the rig had closed control itself");
	}
	udp_socket_close(&s->u_civ);
	udp_socket_close(&s->u_audio);
	udp_socket_close(&s->u_ctl);

	pthread_mutex_lock(&s->lock);
	if (s->info.state != SESSION_LOST && s->info.state != SESSION_FAILED)
		s->info.state = SESSION_CLOSED;
	pthread_mutex_unlock(&s->lock);
	notify(s);

	return NULL;
}

//
// Public API
//

int session_connect(struct session **out, const struct profile *p, const struct session_hooks *h)
{
	struct session *s = calloc(1, sizeof(*s));

	if (s == NULL)
		return -1;

	s->prof = *p;
	if (h != NULL)
		s->hooks = *h;
	s->u_ctl.fd = -1;
	s->u_civ.fd = -1;
	s->u_audio.fd = -1;
	atomic_init(&s->step_hz, 100u);
	atomic_init(&s->freq_lock, false);
	atomic_init(&s->band_exchange, true);
	atomic_init(&s->scope_data, true);
	atomic_init(&s->trace, false);
	atomic_init(&s->power_off, false);
	atomic_init(&s->last_heartbeat, 0);
	atomic_init(&s->tx_mute, false);
	atomic_init(&s->ptt_timeout_en, p->ptt_timeout_enabled);
	atomic_init(&s->ptt_timeout_s, p->ptt_timeout_s < 30 ? 30 : (p->ptt_timeout_s > 999 ? 999 : p->ptt_timeout_s));

	if (p->cap_rate != 0) {
		s->tx = calloc(1, sizeof(*s->tx));
		if (s->tx == NULL) {
			free(s);
			return -1;
		}
		tx_audio_init(s->tx, p->cap_rate);
		tx_audio_set_gain(s->tx, p->mic_gain);
	}

	if (p->dev_rate != 0) {
		s->arx = calloc(1, sizeof(*s->arx));
		if (s->arx == NULL) {
			free(s->tx);
			free(s);
			return -1;
		}
		audio_rx_init(s->arx, p->dev_rate);
		audio_rx_set_gain(s->arx, p->rx_gain != 0 ? p->rx_gain : 100u);	/* 2026-12-12 */
	}

	if (pipe(s->wake) != 0) {
		free(s->arx);
		free(s->tx);
		free(s);
		return -1;
	}
	pthread_mutex_init(&s->lock, NULL);

	if (pthread_create(&s->thread, NULL, net_thread, s) != 0) {
		close(s->wake[0]);
		close(s->wake[1]);
		pthread_mutex_destroy(&s->lock);
		free(s->arx);
		free(s->tx);
		free(s);
		return -1;
	}

	*out = s;
	return 0;
}

void session_disconnect(struct session *s)
{
	const uint8_t b = 1;

	if (s == NULL)
		return;

	s->stop = 1;
	if (write(s->wake[1], &b, 1) < 0) {
		// Thread still sees stop on its next poll timeout (<= 500 ms)
	}
	pthread_join(s->thread, NULL);

	close(s->wake[0]);
	close(s->wake[1]);
	pthread_mutex_destroy(&s->lock);
	if (s->arx != NULL) {
		audio_rx_stop(s->arx);
		free(s->arx);
	}
	if (s->tx != NULL) {
		tx_audio_stop(s->tx);
		free(s->tx);
	}
	free(s);
}

void session_get_info(struct session *s, struct session_info *out)
{
	pthread_mutex_lock(&s->lock);
	*out = s->info;
	pthread_mutex_unlock(&s->lock);
}

int session_civ_send(struct session *s, const uint8_t *civ, size_t len)
{
	const uint8_t b = 1;
	int rc = -1;

	pthread_mutex_lock(&s->lock);
	if (len <= 0xffff && s->civq_len + 2 + len <= sizeof(s->civq)) {
		s->civq[s->civq_len] = (uint8_t)(len & 0xff);
		s->civq[s->civq_len + 1] = (uint8_t)(len >> 8);
		memcpy(s->civq + s->civq_len + 2, civ, len);
		s->civq_len += 2 + len;
		rc = 0;
	}
	pthread_mutex_unlock(&s->lock);

	if (rc == 0 && write(s->wake[1], &b, 1) < 0) {
		// Picked up on the next poll timeout (<= 500 ms)
	}

	return rc;
}

//
// The rig on / off: CI-V 18 01 / 18 00 to the address the rig gave at login, as a frame
// of its own (in standby the rig answers no ID, so no rig file is loaded and a named set
// would be refused). Power on with a run of FE first, as wfview's powerOn: it leaves the
// run out only when the rig file says the rig has LAN, and in standby there is none
// loaded, so over the network too it sends 150 at 115200 baud (fewer at lower rates);
// without them the IC-7851 stayed in standby (2026-11-15). Off as wfview: the frame only
//

int session_power(struct session *s, int on)
{
	struct session_info info;
	uint8_t f[160];
	size_t n = 0;
	size_t fe = 0;

	session_get_info(s, &info);
	if (info.civ_addr == 0x00)
		return -1;

	if (on) {
		fe = info.baudrate == 57600 ? 75 : info.baudrate == 38400 ? 50 : info.baudrate == 19200 ? 25
			: info.baudrate == 9600 ? 13 : info.baudrate == 4800 ? 7 : 150;
		while (n < fe)
			f[n++] = 0xfe;
	}

	f[n++] = 0xfe;
	f[n++] = 0xfe;
	f[n++] = info.civ_addr;
	f[n++] = RIG_CONTROLLER_ADDR;
	f[n++] = 0x18;
	f[n++] = on ? 0x01 : 0x00;
	f[n++] = 0xfd;
	if (session_civ_send(s, f, n) != 0)
		return -1;
	if (!on)
		atomic_store(&s->power_off, true);	/* addition 38: the rig layer afresh */
	return 0;
}

//
// Device callback: fill frames stereo floats (silence without a pipeline).
// The platform must stop its device before session_disconnect().
//

void session_audio_read(struct session *s, float *out, size_t frames)
{
	if (s == NULL || s->arx == NULL) {
		memset(out, 0, frames * 2 * sizeof(float));
		return;
	}

	audio_rx_read(s->arx, out, frames);

	// Keyed from here: RX audio (the radio's monitor) muted locally, the
	// ring still drains so the latency stays where it was
	if (atomic_load_explicit(&s->tx_mute, memory_order_relaxed))
		memset(out, 0, frames * 2 * sizeof(float));
}

void session_set_volume(struct session *s, uint8_t volume)
{
	if (s->arx != NULL)
		audio_rx_set_volume(s->arx, volume);
}

void session_set_audio_route(struct session *s, int route)
{
	if (s->arx != NULL)
		audio_rx_set_route(s->arx, route);
}

void session_set_rx_gain(struct session *s, unsigned int pct)
{
	if (s->arx != NULL)
		audio_rx_set_gain(s->arx, pct);
}

void session_set_rx_volume(struct session *s, int rx, uint8_t volume)
{
	if (s->arx != NULL)
		audio_rx_set_rx_volume(s->arx, rx, volume);
}

size_t session_rx_tap(struct session *s, int rx, float *out, size_t max)
{
	return s->arx != NULL ? audio_rx_tap_read(s->arx, rx, out, max) : 0;
}

uint32_t session_rx_tap_rate(struct session *s)
{
	return s->arx != NULL ? audio_rx_tap_rate(s->arx) : 0;
}

void session_get_state(struct session *s, struct radio_state *out)
{
	pthread_mutex_lock(&s->lock);
	*out = s->state;
	pthread_mutex_unlock(&s->lock);
}

bool session_get_scope_row(struct session *s, int receiver, struct radio_scope_row *out)
{
	bool ok = false;

	if (receiver < 0 || receiver >= RADIO_MAX_RX)
		return false;

	pthread_mutex_lock(&s->lock);
	if (s->rows[receiver].valid) {
		*out = s->rows[receiver];
		ok = true;
	}
	pthread_mutex_unlock(&s->lock);
	return ok;
}

//
// Controls: push onto the queue and wake the network thread
//

static int ctl_push(struct session *s, const struct ctl_cmd *c)
{
	const uint8_t b = 1;
	int rc = 0;

	pthread_mutex_lock(&s->lock);
	if (s->ctlq_n == C_CTL_QUEUE) {
		rc = SESSION_ERR_FULL;
	} else {
		s->ctlq[s->ctlq_n++] = *c;
		s->info.ctl_queued++;
	}
	pthread_mutex_unlock(&s->lock);

	if (rc == 0 && write(s->wake[1], &b, 1) < 0) {
		// Picked up on the next poll timeout (<= 500 ms)
	}

	return rc;
}

int session_set_freq(struct session *s, uint8_t vfo, uint64_t hz)
{
	struct ctl_cmd c;

	if (atomic_load(&s->freq_lock))
		return SESSION_ERR_LOCKED;

	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_FREQ;
	c.vfo = vfo;
	c.u = hz;
	return ctl_push(s, &c);
}

int session_tune(struct session *s, uint8_t vfo, int steps)
{
	struct ctl_cmd c;

	if (atomic_load(&s->freq_lock))
		return SESSION_ERR_LOCKED;

	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_TUNE;
	c.vfo = vfo;
	c.a = steps;
	c.u = atomic_load(&s->step_hz);
	return ctl_push(s, &c);
}

int session_set_rx_freq(struct session *s, uint8_t rx, uint64_t hz)
{
	struct ctl_cmd c;

	if (atomic_load(&s->freq_lock))
		return SESSION_ERR_LOCKED;

	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_RX_FREQ;
	c.vfo = rx;
	c.u = hz;
	return ctl_push(s, &c);
}

int session_tune_rx(struct session *s, uint8_t rx, int steps)
{
	struct ctl_cmd c;

	if (atomic_load(&s->freq_lock))
		return SESSION_ERR_LOCKED;

	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_RX_TUNE;
	c.vfo = rx;
	c.a = steps;
	c.u = atomic_load(&s->step_hz);
	return ctl_push(s, &c);
}

int session_set_mode(struct session *s, uint8_t vfo, int mode_num, int data, int filter)
{
	struct ctl_cmd c;

	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_MODE;
	c.vfo = vfo;
	c.a = mode_num;
	c.b = data;
	c.c = filter;
	return ctl_push(s, &c);
}

int session_set_value(struct session *s, const char *type, uint8_t receiver, int value)
{
	struct ctl_cmd c;

	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_VALUE;
	c.vfo = receiver;
	c.a = value;
	snprintf(c.name, sizeof(c.name), "%s", type);
	return ctl_push(s, &c);
}

//
// Addition 95: sets sent when the session is disconnected
//

static int end_push(struct session *s, const struct ctl_cmd *c)
{
	int rc = 0;

	pthread_mutex_lock(&s->lock);
	if (s->endq_n == C_END_QUEUE)
		rc = SESSION_ERR_FULL;
	else
		s->endq[s->endq_n++] = *c;
	pthread_mutex_unlock(&s->lock);
	return rc;
}

int session_at_end_mode(struct session *s, uint8_t vfo, int mode_num, int data, int filter)
{
	struct ctl_cmd c;

	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_MODE;
	c.vfo = vfo;
	c.a = mode_num;
	c.b = data;
	c.c = filter;
	return end_push(s, &c);
}

int session_at_end_value(struct session *s, const char *type, uint8_t receiver, int value)
{
	struct ctl_cmd c;

	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_VALUE;
	c.vfo = receiver;
	c.a = value;
	snprintf(c.name, sizeof(c.name), "%s", type);
	return end_push(s, &c);
}

int session_set_span(struct session *s, uint8_t receiver, uint32_t half_span_hz)
{
	struct ctl_cmd c;

	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_SPAN;
	c.vfo = receiver;
	c.u = half_span_hz;
	return ctl_push(s, &c);
}

int session_get_value(struct session *s, const char *type, uint8_t receiver)
{
	struct ctl_cmd c;

	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_GET;
	c.vfo = receiver;
	snprintf(c.name, sizeof(c.name), "%s", type);
	return ctl_push(s, &c);
}

void session_set_step(struct session *s, uint32_t hz)
{
	atomic_store(&s->step_hz, hz == 0 ? 1u : hz);
}

uint32_t session_get_step(struct session *s)
{
	return atomic_load(&s->step_hz);
}

void session_set_freq_lock(struct session *s, bool locked)
{
	atomic_store(&s->freq_lock, locked);
}

void session_set_band_exchange(struct session *s, bool on)
{
	atomic_store(&s->band_exchange, on);
}

void session_set_scope_data(struct session *s, bool on)
{
	atomic_store(&s->scope_data, on);
}

void session_set_trace(struct session *s, bool on)
{
	atomic_store(&s->trace, on);
}

bool session_get_freq_lock(struct session *s)
{
	return atomic_load(&s->freq_lock);
}

//
// TX (phase 5)
//

//
// Addition 86: TX inhibited on WFM and the airband (session.h)
//

#define C_AIR_LO_HZ	108000000ull
#define C_AIR_HI_HZ	137000000ull

bool session_tx_inhibited(const struct radio_state *st, const char **why)
{
	const struct radio_rx *r = &st->rx[0];
	const int v = st->split.valid && st->split.value == 1 && r->freq_valid[1] ? 1 : 0;	/* split: VFO B */
	const uint64_t hz = r->freq_valid[v] ? r->freq_hz[v] : 0;
	const struct radio_mode *m = r->mode[v].valid ? &r->mode[v] : &r->mode[0];

	if (m->valid && strcmp(m->name, "WFM") == 0) {
		if (why != NULL)
			*why = "WFM";
		return true;
	}
	if (hz >= C_AIR_LO_HZ && hz < C_AIR_HI_HZ) {
		if (why != NULL)
			*why = "AIRBAND";
		return true;
	}
	return false;
}

// The state now, checked (tx_ptt, tx_tune)
static bool tx_inhibited_now(struct session *s)
{
	struct radio_state *st = malloc(sizeof(*st));
	bool no;

	if (st == NULL)
		return false;
	session_get_state(s, st);
	no = session_tx_inhibited(st, NULL);
	free(st);
	return no;
}

int tx_ptt(struct session *s, int on)
{
	struct ctl_cmd c;
	bool connected;
	bool available;

	pthread_mutex_lock(&s->lock);
	connected = s->info.state == SESSION_CONNECTED;
	available = s->info.tx_available;
	pthread_mutex_unlock(&s->lock);

	// PTT off is always passed on
	if (on) {
		if (!s->prof.enable_ptt)
			return SESSION_ERR_PTT_DISABLED;
		if (!connected)
			return SESSION_ERR_NOT_CONNECTED;
		if (!available)
			return SESSION_ERR_NO_TX;
		if (tx_inhibited_now(s))
			return SESSION_ERR_TX_INHIBIT;	/* addition 86 */
		atomic_store(&s->last_heartbeat, clock_mono_ms());
	}

	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_PTT;
	c.a = on != 0;
	return ctl_push(s, &c);
}

int tx_ptt_heartbeat(struct session *s)
{
	atomic_store(&s->last_heartbeat, clock_mono_ms());
	return 0;
}

int tx_tune(struct session *s)
{
	struct ctl_cmd c;
	bool connected;

	if (!s->prof.enable_ptt)
		return SESSION_ERR_PTT_DISABLED;

	pthread_mutex_lock(&s->lock);
	connected = s->info.state == SESSION_CONNECTED;
	pthread_mutex_unlock(&s->lock);
	if (!connected)
		return SESSION_ERR_NOT_CONNECTED;
	if (tx_inhibited_now(s))
		return SESSION_ERR_TX_INHIBIT;	/* addition 86: the tuner keys the rig too */

	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_ATU_TUNE;
	return ctl_push(s, &c);
}

void tx_set_mic_gain(struct session *s, int percent)
{
	if (s->tx != NULL)
		tx_audio_set_gain(s->tx, percent < 0 ? 0u : (unsigned int)percent);
}

void tx_set_test_tone(struct session *s, int on)
{
	if (s->tx != NULL)
		tx_audio_set_tone(s->tx, on != 0);
}

void tx_set_source(struct session *s, const struct tx_audio_source *src)
{
	if (s->tx != NULL)
		tx_audio_set_source(s->tx, src);
}

void tx_set_mic_mute(struct session *s, int on)
{
	if (s->tx != NULL)
		tx_audio_set_mute(s->tx, on != 0);
}

//
// A rig file command without a value (2026-11-18: VFO A Select, VFO B Select): its bytes
// as a frame of our own to the address from the login; the rig layer encodes values for
// the kinds it knows only. -1 when the rig file has no such set
//

int session_send_cmd(struct session *s, const char *type)
{
	const struct rig_def *def = session_rig_def(s);
	const struct rig_cmd *c = def != NULL ? rigfile_cmd(def, type) : NULL;
	uint8_t f[4 + RIG_CMD_BYTES + 1];
	size_t n = 0;

	if (c == NULL || !c->set || c->n == 0 || s->ctl.civ_id == 0x00)
		return -1;

	f[n++] = 0xfe;
	f[n++] = 0xfe;
	f[n++] = s->ctl.civ_id;
	f[n++] = RIG_CONTROLLER_ADDR;
	memcpy(f + n, c->bytes, c->n);
	n += c->n;
	f[n++] = 0xfd;
	return session_civ_send(s, f, n);
}

void tx_set_ptt_timeout(struct session *s, int enabled, int seconds)
{
	// qBound(30, PTTTimeoutSeconds, 999) as wfview; applies from the next PTT on
	atomic_store(&s->ptt_timeout_s, seconds < 30 ? 30 : (seconds > 999 ? 999 : seconds));
	atomic_store(&s->ptt_timeout_en, enabled != 0);
}

void tx_capture_write(struct session *s, const float *in, size_t frames, int channels)
{
	if (s != NULL && s->tx != NULL)
		tx_audio_write(s->tx, in, frames, channels);
}

void tx_capture_lost(struct session *s)
{
	struct ctl_cmd c;

	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_CAPTURE_LOST;
	if (ctl_push(s, &c) != 0) {
		// Queue full: the heartbeat guard (if set) or PTT timeout still applies
	}
}

const struct rig_def *session_rig_def(struct session *s)
{
	bool valid;

	pthread_mutex_lock(&s->lock);
	valid = s->state.rig_valid;
	pthread_mutex_unlock(&s->lock);
	return valid ? &s->rig.def : NULL;
}

//
// CW text (addition 16)
//

int session_send_cw(struct session *s, const char *text)
{
	const size_t len = strlen(text);
	size_t at = 0;

	if (len == 0)
		return -1;
	while (at < len) {
		struct ctl_cmd c;
		const size_t n = len - at > 30 ? 30 : len - at;
		int rc;

		memset(&c, 0, sizeof(c));
		c.op = SESSION_CTL_CW;
		memcpy(c.name, text + at, n);
		c.name[n] = '\0';
		rc = ctl_push(s, &c);
		if (rc != 0)
			return rc;
		at += n;
	}
	return 0;
}

int session_stop_cw(struct session *s)
{
	struct ctl_cmd c;

	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_CW;
	c.a = 1;
	return ctl_push(s, &c);
}

//
// Memory channels (addition 18)
//

static int mem_ctl(struct session *s, int channel, int select)
{
	struct ctl_cmd c;

	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_MEM;
	c.a = channel;
	c.b = select;
	return ctl_push(s, &c);
}

int session_read_memory(struct session *s, int channel)
{
	return mem_ctl(s, channel, 0);
}

int session_select_memory(struct session *s, int channel)
{
	return mem_ctl(s, channel, 1);
}

bool session_get_memory(struct session *s, int channel, struct radio_memory *out)
{
	const struct rig_def *def = session_rig_def(s);
	bool ok = false;
	int idx;

	if (def == NULL)
		return false;
	idx = channel - def->mem_start;
	if (idx < 0 || idx >= RIG_MAX_MEMORIES)
		return false;
	pthread_mutex_lock(&s->lock);
	if (s->mem[idx].valid) {
		*out = s->mem[idx];
		ok = true;
	}
	pthread_mutex_unlock(&s->lock);
	return ok;
}

uint32_t session_memory_seq(struct session *s)
{
	uint32_t seq;

	pthread_mutex_lock(&s->lock);
	seq = s->mem_seq;
	pthread_mutex_unlock(&s->lock);
	return seq;
}

int session_write_memory(struct session *s, int channel)
{
	return mem_ctl(s, channel, 2);
}

int session_recall_memory(struct session *s, int channel)
{
	return mem_ctl(s, channel, 3);
}

int session_clear_memory(struct session *s, int channel)
{
	return mem_ctl(s, channel, 4);
}

//
// Scope fixed edges (addition 20)
//

static int edge_ctl(struct session *s, int range, int edge, int set, uint64_t low_hz, uint64_t high_hz)
{
	struct ctl_cmd c;

	if (high_hz > (uint64_t)INT32_MAX)
		return -1;
	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_EDGE;
	c.a = range;
	c.b = edge;
	c.vfo = (uint8_t)set;
	c.u = low_hz;
	c.c = (int)high_hz;
	return ctl_push(s, &c);
}

int session_read_fixed_edge(struct session *s, int range, int edge)
{
	return edge_ctl(s, range, edge, 0, 0, 0);
}

int session_set_fixed_edge(struct session *s, int range, int edge, uint64_t low_hz, uint64_t high_hz)
{
	return edge_ctl(s, range, edge, 1, low_hz, high_hz);
}

bool session_get_fixed_edge(struct session *s, int range, int edge, struct radio_scope_edge *out)
{
	bool ok = false;

	if (range < 1 || range > RIG_MAX_EDGE_RANGES || edge < 1 || edge > 4)
		return false;
	pthread_mutex_lock(&s->lock);
	if (s->edge[range - 1][edge - 1].valid) {
		*out = s->edge[range - 1][edge - 1];
		ok = true;
	}
	pthread_mutex_unlock(&s->lock);
	return ok;
}

uint32_t session_fixed_edge_seq(struct session *s)
{
	uint32_t seq;

	pthread_mutex_lock(&s->lock);
	seq = s->edge_seq;
	pthread_mutex_unlock(&s->lock);
	return seq;
}

//
// Band stacking register (addition 39)
//

int session_read_band_stack(struct session *s, int bsr)
{
	struct ctl_cmd c;

	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_BSTACK;
	c.a = bsr;
	return ctl_push(s, &c);
}

bool session_get_band_stack(struct session *s, struct radio_band_stack *out)
{
	bool ok;

	pthread_mutex_lock(&s->lock);
	ok = s->bstack.valid;
	if (ok)
		*out = s->bstack;
	pthread_mutex_unlock(&s->lock);
	return ok;
}

uint32_t session_band_stack_seq(struct session *s)
{
	uint32_t seq;

	pthread_mutex_lock(&s->lock);
	seq = s->bstack_seq;
	pthread_mutex_unlock(&s->lock);
	return seq;
}

//
// Addition 57: the band stacking registers 1-3 of a band, read one by one; the answers as
// last read (any band: compare out[].bsr), and a count that changes with each
//

int session_read_band_stack_reg(struct session *s, int bsr, int reg)
{
	struct ctl_cmd c;

	if (reg < 1 || reg > 3)
		return -1;
	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_BSTACK;
	c.a = bsr;
	c.b = reg;
	return ctl_push(s, &c);
}

uint32_t session_get_band_stack_regs(struct session *s, struct radio_band_stack out[3])
{
	uint32_t seq;

	pthread_mutex_lock(&s->lock);
	memcpy(out, s->bstack_reg, sizeof(s->bstack_reg));
	seq = s->bstack_reg_seq;
	pthread_mutex_unlock(&s->lock);
	return seq;
}

int session_memory_group_step(struct session *s, int dir)
{
	struct ctl_cmd c;

	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_MEM_GROUP;
	c.a = dir < 0 ? -1 : 1;
	return ctl_push(s, &c);
}

int session_band_stack_apply(struct session *s, uint8_t receiver, const struct radio_band_stack *b)
{
	struct ctl_cmd c;

	if (b == NULL || !b->valid || (!b->tone_valid && !b->dup_valid && b->tone_tenths == 0 && b->tsql_tenths == 0))
		return -1;
	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_BSTACK_APPLY;
	c.vfo = receiver;
	c.a = (b->tone_mode & 0xff) | (b->tone_valid ? 0x100 : 0) | (b->dup_valid ? 0x200 : 0) | ((b->duplex & 0x0f) << 12);
	c.b = b->tone_tenths;
	c.c = b->tsql_tenths;
	c.u = b->offset_hz;
	return ctl_push(s, &c);
}

int session_set_dv_tx(struct session *s, const char *ur, const char *r1, const char *r2)
{
	const char *const f[3] = { ur, r1, r2 };
	struct ctl_cmd c;

	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_DV_TX;
	for (size_t k = 0; k < 3; k++) {
		size_t i = 0;

		for (; f[k] != NULL && f[k][i] != '\0' && i < 8; i++)
			c.name[k * 8 + i] = f[k][i];
		for (; i < 8; i++)
			c.name[k * 8 + i] = ' ';
	}
	return ctl_push(s, &c);
}

size_t session_tx_tap(struct session *s, float *out, size_t max)
{
	return s->tx != NULL ? tx_audio_tap_read(s->tx, out, max) : 0;
}

uint32_t session_tx_tap_rate(struct session *s)
{
	return s->tx != NULL ? tx_audio_tap_rate(s->tx) : 0;
}

int session_memory_write_raw(struct session *s, int channel, const uint8_t *raw, size_t len)
{
	struct ctl_cmd c;

	if (raw == NULL || len == 0 || len > RADIO_MEM_RAW)
		return -1;
	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_MEM_RAW;
	c.a = channel;
	memcpy(c.blob, raw, len);
	c.blob_n = (uint8_t)len;
	return ctl_push(s, &c);
}

// Addition 83: a channel's name (session.h)
int session_memory_name(struct session *s, int channel, const char *name)
{
	struct ctl_cmd c;

	if (name == NULL || strlen(name) >= sizeof(c.name))
		return -1;
	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_MEM_NAME;
	c.a = channel;
	snprintf(c.name, sizeof(c.name), "%s", name);
	return ctl_push(s, &c);
}

// Addition 84: a channel edited in place (session.h)
int session_memory_edit(struct session *s, int channel, const struct radio_mem_edit *e)
{
	struct ctl_cmd c;

	_Static_assert(sizeof(struct radio_mem_edit) <= sizeof(c.blob), "the edit fits the blob");
	if (e == NULL)
		return -1;
	memset(&c, 0, sizeof(c));
	c.op = SESSION_CTL_MEM_EDIT;
	c.a = channel;
	memcpy(c.blob, e, sizeof(*e));
	c.blob_n = (uint8_t)sizeof(*e);
	return ctl_push(s, &c);
}
