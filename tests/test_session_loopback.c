// SPDX-License-Identifier: GPL-3.0-or-later
//
// Host test: full session over loopback against a minimal fake server
// (control handshake, stream request, CI-V open + data, audio data,
// clean disconnect). Exercises sockets, the network thread and timers.
//

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "core/proto.h"
#include "core/session.h"
#include "core/udp_socket.h"

static int G_FAILS;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
		G_FAILS++; \
	} \
} while (0)

#define SRV_ID 0x7a7a7a7au

struct fake_server {
	int fd[3];
	uint16_t port[3];
	struct sockaddr_in peer[3];
	int have_peer[3];
	uint16_t seq[3];
	int civ_open;
	int got_disconnect;
	int got_stream_disc[3];
	int got_token_remove;
	int got_login;
	int got_request;
	int reject_login;
	int got_id_query;
	int busy_logins;	/* answer "busy, our own name" to this many logins */
	int mod_value;		/* the rig's DATA OFF MOD (X6100.rig: 0 MIC, 3 LAN) */
	int mod_sets;		/* sets of it received */
	int no_audio;		/* send CI-V only, no audio data */
};

static int srv_socket(uint16_t *port)
{
	struct sockaddr_in sa;
	socklen_t sl = sizeof(sa);
	int fd = socket(AF_INET, SOCK_DGRAM, 0);

	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (fd < 0 || bind(fd, (struct sockaddr *)(void *)&sa, sizeof(sa)) != 0)
		return -1;
	getsockname(fd, (struct sockaddr *)(void *)&sa, &sl);
	*port = ntohs(sa.sin_port);
	return fd;
}

static void srv_send(struct fake_server *f, int i, uint8_t *p, size_t len, int tracked)
{
	if (!f->have_peer[i])
		return;
	if (tracked) {
		f->seq[i]++;
		proto_put_le16(p + PROTO_OFF_SEQ, f->seq[i]);
	}
	sendto(f->fd[i], p, len, 0, (struct sockaddr *)(void *)&f->peer[i], sizeof(f->peer[i]));
}

static void srv_hdr(uint8_t *p, size_t len, uint16_t type)
{
	memset(p, 0, len);
	proto_put_le32(p + PROTO_OFF_LEN, (uint32_t)len);
	proto_put_le16(p + PROTO_OFF_TYPE, type);
	proto_put_le32(p + PROTO_OFF_SENTID, SRV_ID);
}

static void srv_handle_control(struct fake_server *f, const uint8_t *b, size_t len)
{
	uint8_t p[PROTO_CAPABILITIES_SIZE + PROTO_RADIO_CAP_SIZE];
	const uint16_t type = proto_get_le16(b + PROTO_OFF_TYPE);

	if (len == PROTO_CONTROL_SIZE && type == PROTO_TYPE_AREYOUTHERE) {
		srv_hdr(p, PROTO_CONTROL_SIZE, PROTO_TYPE_IAMHERE);
		srv_send(f, 0, p, PROTO_CONTROL_SIZE, 0);
	} else if (len == PROTO_CONTROL_SIZE && type == PROTO_TYPE_READY) {
		srv_hdr(p, PROTO_CONTROL_SIZE, PROTO_TYPE_READY);
		srv_send(f, 0, p, PROTO_CONTROL_SIZE, 0);
	} else if (len == PROTO_CONTROL_SIZE && type == PROTO_TYPE_DISCONNECT) {
		f->got_disconnect++;
	} else if (len == PROTO_LOGIN_SIZE) {
		f->got_login++;
		srv_hdr(p, PROTO_LOGIN_RESPONSE_SIZE, 0);
		memcpy(p + 0x1a, b + 0x1a, 2);
		proto_put_le32(p + 0x1c, 0x12345678u);
		memcpy(p + 0x40, "WFVIEW", 6);
		if (f->reject_login)
			proto_put_le32(p + 0x30, 0xfeffffffu);
		srv_send(f, 0, p, PROTO_LOGIN_RESPONSE_SIZE, 1);
	} else if (len == PROTO_TOKEN_SIZE && b[0x15] == 0x01) {
		f->got_token_remove++;
	} else if (len == PROTO_TOKEN_SIZE && b[0x15] == 0x02) {
		srv_hdr(p, sizeof(p), 0);
		proto_put_le16(p + 0x40, 1);
		proto_put_le16(p + PROTO_CAPABILITIES_SIZE + 0x07, 0x8010);
		memcpy(p + PROTO_CAPABILITIES_SIZE + 0x10, "X6100", 5);
		p[PROTO_CAPABILITIES_SIZE + 0x52] = 0x61;
		proto_put_le16(p + PROTO_CAPABILITIES_SIZE + 0x55, 0x8b);
		proto_put_be32(p + PROTO_CAPABILITIES_SIZE + 0x5a, 115200);
		srv_send(f, 0, p, sizeof(p), 1);

		srv_hdr(p, PROTO_CONNINFO_SIZE, 0);
		proto_put_le16(p + 0x27, 0x8010);
		memcpy(p + 0x40, "X6100", 5);
		if (f->busy_logins > 0) {
			// Still held by our old session: busy, our own client name, its address
			f->busy_logins--;
			proto_put_le32(p + 0x60, 1);
			memcpy(p + 0x64, "test-wfview", 11);
			p[0x84] = 127;
			p[0x87] = 1;
		}
		srv_send(f, 0, p, PROTO_CONNINFO_SIZE, 1);
	} else if (len == PROTO_CONNINFO_SIZE && b[0x15] == 0x03) {
		f->got_request++;
		srv_hdr(p, PROTO_STATUS_SIZE, 0);
		proto_put_be16(p + 0x42, f->port[1]);
		proto_put_be16(p + 0x46, f->port[2]);
		srv_send(f, 0, p, PROTO_STATUS_SIZE, 1);
	}
}

static void srv_handle_stream(struct fake_server *f, int i, const uint8_t *b, size_t len)
{
	uint8_t p[0x40];
	const uint16_t type = proto_get_le16(b + PROTO_OFF_TYPE);

	if (len == PROTO_CONTROL_SIZE && type == PROTO_TYPE_AREYOUTHERE) {
		srv_hdr(p, PROTO_CONTROL_SIZE, PROTO_TYPE_IAMHERE);
		srv_send(f, i, p, PROTO_CONTROL_SIZE, 0);
	} else if (len == PROTO_CONTROL_SIZE && type == PROTO_TYPE_READY) {
		srv_hdr(p, PROTO_CONTROL_SIZE, PROTO_TYPE_READY);
		srv_send(f, i, p, PROTO_CONTROL_SIZE, 0);
	} else if (len == PROTO_CONTROL_SIZE && type == PROTO_TYPE_DISCONNECT) {
		f->got_stream_disc[i]++;
	} else if (i == 1 && len == PROTO_OPENCLOSE_SIZE && b[0x15] == 0x04) {
		f->civ_open = 1;
	} else if (i == 1 && len >= 0x15 + 9 && b[0x10] == 0xc1 && b[0x15 + 4] == 0x1a && b[0x15 + 5] == 0x05 &&
			b[0x15 + 6] == 0x01 && b[0x15 + 7] == 0x18) {
		// DATA OFF MOD (Data Off Mod Input, 1A 05 01 18): a set has a value byte, an ask not
		static uint8_t a[] = { 0xfe, 0xfe, 0xe1, 0x61, 0x1a, 0x05, 0x01, 0x18, 0x00, 0xfd };
		uint8_t q[0x15 + sizeof(a)];

		if (b[0x15 + 8] != 0xfd) {
			f->mod_value = (b[0x15 + 8] >> 4) * 10 + (b[0x15 + 8] & 0x0f);
			f->mod_sets++;
		} else {
			a[8] = (uint8_t)((f->mod_value / 10) << 4 | f->mod_value % 10);
			srv_hdr(q, sizeof(q), 0);
			q[0x10] = 0xc1;
			proto_put_le16(q + 0x11, sizeof(a));
			memcpy(q + 0x15, a, sizeof(a));
			srv_send(f, 1, q, sizeof(q), 1);
		}
	} else if (i == 1 && len >= 0x15 + 7 && b[0x10] == 0xc1 && b[0x15 + 4] == 0x19 && b[0x15 + 5] == 0x00) {
		// Transceiver ID query on CI-V: answer as an X6100
		static const uint8_t C_ID[] = { 0xfe, 0xfe, 0xe1, 0x61, 0x19, 0x00, 0x61, 0xfd };
		uint8_t q[0x15 + sizeof(C_ID)];

		srv_hdr(q, sizeof(q), 0);
		q[0x10] = 0xc1;
		proto_put_le16(q + 0x11, sizeof(C_ID));
		memcpy(q + 0x15, C_ID, sizeof(C_ID));
		srv_send(f, 1, q, sizeof(q), 1);
		f->got_id_query++;
	}
}

static void srv_poll(struct fake_server *f, int ms)
{
	struct pollfd pfd[3];
	int i;

	for (i = 0; i < 3; i++) {
		pfd[i].fd = f->fd[i];
		pfd[i].events = POLLIN;
	}

	if (poll(pfd, 3, ms) <= 0)
		return;

	for (i = 0; i < 3; i++) {
		uint8_t b[PROTO_MAX_PACKET];
		struct sockaddr_in from;
		socklen_t fl = sizeof(from);
		ssize_t n;

		if (!(pfd[i].revents & POLLIN))
			continue;
		n = recvfrom(f->fd[i], b, sizeof(b), 0, (struct sockaddr *)(void *)&from, &fl);
		if (n < PROTO_CONTROL_SIZE)
			continue;
		f->peer[i] = from;
		f->have_peer[i] = 1;
		if (i == 0)
			srv_handle_control(f, b, (size_t)n);
		else
			srv_handle_stream(f, i, b, (size_t)n);
	}
}

static void srv_send_data(struct fake_server *f)
{
	uint8_t p[0x40];
	const uint8_t civ[] = { 0xfe, 0xfe, 0xe0, 0x61, 0x03, 0x00, 0x00, 0x10, 0x14, 0x00, 0xfd };

	if (f->civ_open) {
		srv_hdr(p, 0x15 + sizeof(civ), 0);
		p[0x10] = 0xc1;
		proto_put_le16(p + 0x11, sizeof(civ));
		memcpy(p + 0x15, civ, sizeof(civ));
		srv_send(f, 1, p, 0x15 + sizeof(civ), 1);
	}

	if (f->have_peer[2] && !f->no_audio) {
		srv_hdr(p, 0x18 + 0x20, 0);
		memset(p + 0x18, 0x40, 0x20);
		srv_send(f, 2, p, 0x18 + 0x20, 1);
	}
}

int main(void)
{
	struct fake_server f;
	struct profile p;
	struct session *s = NULL;
	struct session_info info;
	struct radio_state rs;
	int64_t until;
	int i;

	memset(&f, 0, sizeof(f));
	for (i = 0; i < 3; i++) {
		f.fd[i] = srv_socket(&f.port[i]);
		CHECK(f.fd[i] >= 0);
	}

	memset(&p, 0, sizeof(p));
	snprintf(p.host, sizeof(p.host), "%s", "127.0.0.1");
	p.port_control = f.port[0];
	snprintf(p.username, sizeof(p.username), "%s", "user");
	snprintf(p.password, sizeof(p.password), "%s", "pass");
	snprintf(p.client_name, sizeof(p.client_name), "%s", "test");
	p.rx_codec = 0x04;
	p.rx_sample = 48000;
	p.rx_latency = 150;
	p.dev_rate = 48000;
	snprintf(p.rig_dir, sizeof(p.rig_dir), "%s", "rigs");
	p.lan_mod = true;

	CHECK(session_connect(&s, &p, NULL) == 0);

	// Run the fake server for up to 3 s, sending data every 20 ms once open
	until = clock_mono_ms() + 5000;
	while (clock_mono_ms() < until) {
		srv_poll(&f, 20);
		srv_send_data(&f);
		session_get_info(s, &info);
		session_get_state(s, &rs);
		if (info.state == SESSION_CONNECTED && info.civ_frames > 5 && info.audio_packets > 5 && rs.rig_valid)
			break;
	}

	session_get_info(s, &info);
	CHECK(f.got_login == 1);
	CHECK(f.got_request == 1);
	CHECK(f.civ_open == 1);
	CHECK(info.state == SESSION_CONNECTED);
	CHECK(info.civ_addr == 0x61);
	CHECK(strcmp(info.radio_name, "X6100") == 0);
	CHECK(strcmp(info.connection, "WFVIEW") == 0);
	CHECK(info.civ_frames > 5);
	CHECK(info.audio_packets > 5);

	// Rig layer: Transceiver ID answered, X6100.rig loaded from rigs/
	session_get_state(s, &rs);
	CHECK(f.got_id_query >= 1);
	CHECK(rs.rig_valid);
	CHECK(rs.model_id == 0x61);
	CHECK(strcmp(rs.model, "X6100") == 0);

	// RX pipeline: PCM16 0x4040 reaches the ring on both channels after the silence pre-fill
	{
		static float buf[48000 * 2];
		size_t k;
		int found = 0;

		session_audio_read(s, buf, 48000);
		for (k = 0; k < 48000; k++) {
			if (buf[k * 2] != 0.0f) {
				found = (buf[k * 2] > 0.5f && buf[k * 2] == buf[k * 2 + 1]);
				break;
			}
		}
		CHECK(found);
		CHECK(info.rx_codec == 0x04);
	}

	// DATA OFF MOD (p.lan_mod): MIC on the rig, LAN once the rig file is in
	until = clock_mono_ms() + 5000;
	while (clock_mono_ms() < until && f.mod_sets == 0) {
		srv_poll(&f, 20);
		srv_send_data(&f);
	}
	CHECK(f.mod_sets == 1);
	CHECK(f.mod_value == 3);

	// Addition 31: a rig file command without a value (VFO Swap A/B, 07 B0) is in the
	// CI-V trace, which goes to stderr: caught in a file for the check
	{
		char path[] = "/tmp/test_trace_XXXXXX";
		const int tfd = mkstemp(path);
		const int saved = dup(STDERR_FILENO);
		char text[65536];
		size_t got = 0;
		FILE *tf;

		CHECK(tfd >= 0 && saved >= 0);
		fflush(stderr);
		dup2(tfd, STDERR_FILENO);
		session_set_trace(s, true);
		CHECK(session_send_cmd(s, "VFO Swap A/B") == 0);
		until = clock_mono_ms() + 600;
		while (clock_mono_ms() < until) {
			srv_poll(&f, 20);
			srv_send_data(&f);
		}
		session_set_trace(s, false);
		srv_poll(&f, 100);
		fflush(stderr);
		dup2(saved, STDERR_FILENO);
		close(saved);
		tf = fdopen(tfd, "r");
		CHECK(tf != NULL);
		if (tf != NULL) {
			rewind(tf);
			got = fread(text, 1, sizeof(text) - 1, tf);
			fclose(tf);
		}
		text[got] = '\0';
		unlink(path);
		CHECK(strstr(text, "civ > fe fe 61 e1 07 b0 fd\n") != NULL);
	}

	session_disconnect(s);

	// Collect the disconnect packets: the token back, and 0x05 three times on each stream
	// (the session lingers after the shutdown; the server reads its queue only now)
	until = clock_mono_ms() + 500;
	while (clock_mono_ms() < until)
		srv_poll(&f, 20);
	CHECK(f.got_token_remove == 1);
	CHECK(f.got_disconnect == 3);
	CHECK(f.got_stream_disc[1] == 3);
	CHECK(f.got_stream_disc[2] == 3);
	CHECK(f.mod_sets == 2);
	CHECK(f.mod_value == 0);	/* MIC back on the rig */
	p.lan_mod = false;

	// The rig closes control: the session must end as lost, with the reason in the status
	f.civ_open = 0;
	f.got_id_query = 0;
	CHECK(session_connect(&s, &p, NULL) == 0);
	until = clock_mono_ms() + 5000;
	while (clock_mono_ms() < until) {
		srv_poll(&f, 20);
		srv_send_data(&f);
		session_get_info(s, &info);
		if (info.state == SESSION_CONNECTED && info.civ_frames > 5)
			break;
	}
	CHECK(info.state == SESSION_CONNECTED);
	{
		uint8_t d[PROTO_CONTROL_SIZE];

		srv_hdr(d, sizeof(d), PROTO_TYPE_DISCONNECT);
		srv_send(&f, 0, d, sizeof(d), 0);
	}
	until = clock_mono_ms() + 2000;
	while (clock_mono_ms() < until) {
		srv_poll(&f, 20);
		session_get_info(s, &info);
		if (info.state == SESSION_LOST)
			break;
	}
	CHECK(info.state == SESSION_LOST);
	CHECK(strcmp(info.status, "Radio closed the control stream") == 0);
	session_disconnect(s);

	// Busy, our own name (old session still closing): logged out and in again, then in
	until = clock_mono_ms() + 500;
	while (clock_mono_ms() < until)
		srv_poll(&f, 20);
	f.civ_open = 0;
	f.got_login = 0;
	f.got_token_remove = 0;
	f.busy_logins = 2;
	CHECK(session_connect(&s, &p, NULL) == 0);
	until = clock_mono_ms() + 10000;
	while (clock_mono_ms() < until) {
		srv_poll(&f, 20);
		srv_send_data(&f);
		session_get_info(s, &info);
		if (info.state == SESSION_CONNECTED && info.civ_frames > 5)
			break;
	}
	CHECK(info.state == SESSION_CONNECTED);
	CHECK(f.got_login == 3);
	CHECK(f.got_token_remove == 2);
	CHECK(f.busy_logins == 0);

	// The rig stops its audio, CI-V goes on (2026-11-18): lost after 5 s, the reason in
	// the status (the app connects again on a lost link)
	f.no_audio = 1;
	until = clock_mono_ms() + 8000;
	while (clock_mono_ms() < until) {
		srv_poll(&f, 20);
		srv_send_data(&f);
		session_get_info(s, &info);
		if (info.state == SESSION_LOST)
			break;
	}
	CHECK(info.state == SESSION_LOST);
	CHECK(strcmp(info.status, "No audio from the radio") == 0);
	f.no_audio = 0;
	session_disconnect(s);

	// Addition 28: a server that sends no audio at all (wfserver on an X6100 without
	// audio): the link stays
	f.no_audio = 1;
	CHECK(session_connect(&s, &p, NULL) == 0);
	until = clock_mono_ms() + 7000;
	while (clock_mono_ms() < until) {
		srv_poll(&f, 20);
		srv_send_data(&f);
		session_get_info(s, &info);
		if (info.state == SESSION_LOST)
			break;
	}
	CHECK(info.state == SESSION_CONNECTED);
	f.no_audio = 0;
	session_disconnect(s);

	// Second run: server rejects the login; reason and wfview's text must reach the snapshot
	f.reject_login = 1;
	f.got_login = 0;
	CHECK(session_connect(&s, &p, NULL) == 0);
	until = clock_mono_ms() + 5000;
	while (clock_mono_ms() < until) {
		srv_poll(&f, 20);
		session_get_info(s, &info);
		if (info.state == SESSION_FAILED)
			break;
	}
	session_get_info(s, &info);
	CHECK(f.got_login == 1);
	CHECK(info.state == SESSION_FAILED);
	CHECK(info.reason == SESSION_REASON_AUTH);
	CHECK(strcmp(info.status, "Invalid Username/Password") == 0);
	session_disconnect(s);

	// Addition 93: the second address. 1 the first is silent (a bound socket nobody
	// answers from, as a public address without hairpin NAT); 2 the first does not
	// resolve; 3 the first answers: the second never asked; 4 no fallback given
	f.reject_login = 0;
	for (int k = 1; k <= 4; k++) {
		uint16_t mute_port = 0;
		const int mute = srv_socket(&mute_port);
		const int64_t t0 = clock_mono_ms();
		uint8_t b[64];

		CHECK(mute >= 0);
		until = clock_mono_ms() + 300;
		while (clock_mono_ms() < until)
			srv_poll(&f, 20);
		f.civ_open = 0;
		f.got_login = 0;
		p.port_control = k == 3 ? f.port[0] : mute_port;
		snprintf(p.host, sizeof(p.host), "%s", k == 2 ? "no-such-host.invalid" : "127.0.0.1");
		snprintf(p.host_alt, sizeof(p.host_alt), "127.0.0.1:%u", (unsigned int)(k == 3 ? mute_port : f.port[0]));
		if (k == 4)
			p.host_alt[0] = '\0';
		CHECK(session_connect(&s, &p, NULL) == 0);
		until = clock_mono_ms() + (k == 4 ? 4000 : 15000);
		while (clock_mono_ms() < until) {
			srv_poll(&f, 20);
			srv_send_data(&f);
			session_get_info(s, &info);
			if (info.state == SESSION_CONNECTED && info.civ_frames > 5)
				break;
		}
		if (k == 4) {
			CHECK(info.state == SESSION_CONNECTING && f.got_login == 0);
		} else {
			CHECK(info.state == SESSION_CONNECTED);
			CHECK(info.host_alt == (k != 3));
			CHECK(f.got_login == 1);
		}
		if (k == 1)
			CHECK(clock_mono_ms() - t0 >= 3000);
		// Case 3 past the 3 s: still on the first, the second heard nothing
		if (k == 3) {
			until = clock_mono_ms() + 3500;
			while (clock_mono_ms() < until) {
				srv_poll(&f, 20);
				srv_send_data(&f);
			}
			session_get_info(s, &info);
			CHECK(info.state == SESSION_CONNECTED && !info.host_alt);
			CHECK(recv(mute, b, sizeof(b), MSG_DONTWAIT) < 0);
		}
		session_disconnect(s);
		close(mute);
	}

	for (i = 0; i < 3; i++)
		close(f.fd[i]);

	if (G_FAILS != 0) {
		fprintf(stderr, "test_session_loopback: %d failure(s)\n", G_FAILS);
		return EXIT_FAILURE;
	}

	return EXIT_SUCCESS;
}
