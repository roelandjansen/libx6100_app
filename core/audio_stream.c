// SPDX-License-Identifier: GPL-3.0-or-later
//
// Audio UDP stream: RX and TX audio packets, late-packet drop, 30 s watchdog.
//
// Port of the stream part of icomUdpAudio from wfview main
// src/radio/icomudpaudio.cpp,
// wfview is copyright 2017-2026 Elliott H. Liggett (W6EL) and Phil Taylor (M0VSE), GPLv3.
//

#include "core/audio_stream.h"

#include <string.h>

#include "core/ping_delay.h"

#define C_LATE_RESET_MS	1000	/* all audio dropped as late this long: the delay estimate starts afresh */

//
// Start the player; as wfview startAudio() this also sends are-you-there
//

static void start_audio(struct audio_stream *a, int64_t now_ms, bool send_ayt)
{
	if (send_ayt)
		udp_stream_send_control(&a->s, false, PROTO_TYPE_AREYOUTHERE, 0, now_ms);

	a->playing = true;
	if (a->ev.start != NULL)
		a->ev.start(a->ev.ctx);
}

void audio_stream_init(struct audio_stream *a, const struct udp_io *io, uint32_t my_id,
		const struct audio_rx_events *ev, uint16_t rx_latency_ms, int64_t now_ms)
{
	memset(a, 0, sizeof(*a));
	a->ev = *ev;
	a->rx_latency_ms = rx_latency_ms;
	a->last_audio = now_ms;

	// udp_stream_init sends the first are-you-there for the audio kind
	udp_stream_init(&a->s, UDP_STREAM_AUDIO, io, my_id, now_ms);
	start_audio(a, now_ms, false);
	a->t_watchdog = now_ms + PROTO_WATCHDOG_PERIOD;
}

void audio_stream_close(struct audio_stream *a)
{
	if (a->playing && a->ev.stop != NULL)
		a->ev.stop(a->ev.ctx);
	a->playing = false;
	a->t_watchdog = 0;
	udp_stream_close(&a->s);
}

void audio_stream_receive(struct audio_stream *a, const uint8_t *buf, size_t len, int64_t now_ms)
{
	// The length first (security review 2026-12-21: the header was read before it; harmless
	// with the caller's fixed-size buffer, not for any other caller)
	if (len >= AUDIO_HEADER && len != PROTO_CONTROL_SIZE &&
			proto_get_le16(buf + PROTO_OFF_TYPE) != 0x01 &&
			proto_get_le32(buf + PROTO_OFF_LEN) >= 0x20) {
		const uint16_t seq = proto_get_le16(buf + PROTO_OFF_SEQ);

		if (seq == 0)
			a->seq_prefix++;

		if (!a->playing)
			start_audio(a, now_ms, true);

		// Late audio is dropped (wfview). Addition (2026-11-19, not in wfview): when every
		// packet has been dropped for C_LATE_RESET_MS the estimate is taken as stuck (a
		// step of the rig's clock in its ping stamps, a stall: up to two 10 s windows of
		// silence, now and then "no audio" until a new connect) and starts afresh
		if (a->s.ping_lateness_ms > ping_delay_drop_threshold_ms(a->rx_latency_ms) && a->t_late_since == 0)
			a->t_late_since = now_ms;
		if (a->t_late_since != 0 && now_ms - a->t_late_since >= C_LATE_RESET_MS) {
			ping_delay_reset(&a->s.ping_delay);
			a->s.ping_lateness_ms = 0;
			a->t_late_since = 0;
			a->late_resets++;
		}

		if (a->s.ping_lateness_ms > ping_delay_drop_threshold_ms(a->rx_latency_ms)) {
			a->dropped_late++;
		} else {
			a->t_late_since = 0;
			a->packets_rx++;
			if (a->ev.data != NULL)
				a->ev.data(a->ev.ctx, ((uint32_t)a->seq_prefix << 16) | seq,
						buf + AUDIO_HEADER, len - AUDIO_HEADER);
			a->last_audio = now_ms;
		}
	}

	udp_stream_receive(&a->s, buf, len, now_ms);
}

void audio_stream_tick(struct audio_stream *a, int64_t now_ms)
{
	if (a->t_watchdog != 0 && now_ms >= a->t_watchdog) {
		if (now_ms - a->last_audio > AUDIO_WATCHDOG_MS) {
			if (!a->alerted) {
				a->alerted = true;
				if (a->playing && a->ev.stop != NULL)
					a->ev.stop(a->ev.ctx);
				a->playing = false;
			}
		} else {
			a->alerted = false;
		}
		a->t_watchdog = now_ms + PROTO_WATCHDOG_PERIOD;
	}

	udp_stream_tick(&a->s, now_ms);
}

int64_t audio_stream_next_deadline(const struct audio_stream *a)
{
	int64_t t = udp_stream_next_deadline(&a->s);

	if (a->t_watchdog != 0 && (t == 0 || a->t_watchdog < t))
		t = a->t_watchdog;

	return t;
}

//
// TX audio packets as wfview icomUdpAudio::receiveAudioData()
//

int audio_stream_send_tx(struct audio_stream *a, const uint8_t *data, size_t len, int64_t now_ms)
{
	uint8_t pkt[AUDIO_HEADER + AUDIO_TX_CHUNK];
	size_t off = 0;
	int rc = 0;

	while (off < len) {
		const size_t n = len - off > AUDIO_TX_CHUNK ? AUDIO_TX_CHUNK : len - off;

		memset(pkt, 0, AUDIO_HEADER);
		proto_put_le32(pkt + PROTO_OFF_LEN, (uint32_t)(AUDIO_HEADER + n));
		proto_put_le32(pkt + PROTO_OFF_SENTID, a->s.my_id);
		proto_put_le32(pkt + PROTO_OFF_RCVDID, a->s.remote_id);
		proto_put_le16(pkt + AUDIO_OFF_IDENT, n == 0xa0 ? 0x9781 : 0x0080);
		proto_put_be16(pkt + AUDIO_OFF_SENDSEQ, a->tx_audio_seq);
		proto_put_be16(pkt + AUDIO_OFF_DATALEN, (uint16_t)n);
		memcpy(pkt + AUDIO_HEADER, data + off, n);

		if (udp_stream_send_tracked(&a->s, pkt, AUDIO_HEADER + n, now_ms) != 0)
			rc = -1;
		a->tx_audio_seq++;
		a->packets_tx++;
		a->bytes_tx += (uint32_t)n;
		off += n;
	}

	return rc;
}
