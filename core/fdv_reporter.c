// SPDX-License-Identifier: GPL-3.0-or-later
//
// FreeDV Reporter (core addition 92, 2026-12-24). See fdv_reporter.h.
//

#include "core/fdv_reporter.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdarg.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "core/dv.h"
#include "core/fdv.h"
#include "core/udp_socket.h"

#define C_HOST		"qso.freedv.org"
#define C_PORT		"80"
#define C_PROTOCOL	2		/* FREEDV_REPORTER_PROTOCOL_VERSION */
#define C_CONNECT_MS	8000		/* TCP connect and the HTTP upgrade */
#define C_RETRY_MS	30000		/* after a failed connection */
#define C_REFUSED_MS	120000		/* after the server refused us */
#define C_PING_SLACK_MS	5000		/* on top of the server's pingInterval + pingTimeout */
#define C_PING_MAX_MS	600000		/* largest pingInterval and pingTimeout taken from the server */
#define C_SEND_MS	10000		/* a send that takes longer closes the connection */
#define C_FREQ_STABLE_MS 1000		/* a new frequency sent once it stood this long (tuning) */
#define C_RX_Q		8		/* rx reports not sent yet */
#define C_MSG		2048		/* the longest server message read; longer ones are skipped */
#define C_RXBUF		8192

#ifdef MSG_NOSIGNAL
#define C_SEND_FLAGS	MSG_NOSIGNAL
#else
#define C_SEND_FLAGS	0
#endif

struct rx_report {
	char call[16];
	int snr;
	bool v2;
};

//
// What the main thread wants, and what the worker shows: under the lock
//
static struct {
	pthread_mutex_t lock;
	pthread_t thread;
	bool started;
	bool quit;

	bool enabled;
	char grid[9];
	char host[64];		// "host" or "host:port"
	char software[64];	// the station's software and version, as the server lists it
	void (*log)(const char *msg, void *ud);
	void *log_ud;

	bool want;		// enabled, RECEIVE runs, call and grid set
	char call[16];
	uint64_t freq_hz;
	char sideband[4];	// "USB", "LSB" or ""
	bool v2;
	bool tx;
	struct rx_report rxq[C_RX_Q];
	int rxq_n;
	uint32_t calls_seen;	// fdv's call counter at the last pass
	bool calls_init;

	struct fdvr_status st;
} G = { .lock = PTHREAD_MUTEX_INITIALIZER, .software = "libx6100_app" };

//
// The worker's connection
//
struct rep_conn {
	int fd;
	bool ready;		// connection_successful: report
	int64_t last_rx_ms;
	int64_t ping_ms;	// pingInterval + pingTimeout from the open packet
	char call[16];		// the identity connected with: a change reconnects
	char grid[9];
	char host[64];
	uint8_t rx[C_RXBUF];
	size_t rx_n;
	uint64_t skip;		// payload bytes of a long message still to drop
	char msg[C_MSG + 1];	// a text message assembled from its frames
	size_t msg_n;
	bool msg_bad;		// this message is being dropped (too long)
	// What the server was told last
	bool sent_freq;
	uint64_t freq_hz;
	char sideband[4];
	bool sent_tx;
	bool v2;
	bool tx;
	uint64_t pend_hz;	// a new frequency and when it was first seen
	int64_t pend_ms;
};

static void set_status(enum fdvr_state s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));



static void set_status(enum fdvr_state s, const char *fmt, ...)
{
	va_list ap;

	pthread_mutex_lock(&G.lock);
	G.st.state = s;
	va_start(ap, fmt);
	vsnprintf(G.st.note, sizeof(G.st.note), fmt, ap);
	va_end(ap);
	pthread_mutex_unlock(&G.lock);
}

static void rep_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static void rep_log(const char *fmt, ...)
{
	void (*fn)(const char *, void *);
	void *ud;
	char t[160];
	va_list ap;

	pthread_mutex_lock(&G.lock);
	fn = G.log;
	ud = G.log_ud;
	pthread_mutex_unlock(&G.lock);
	if (fn == NULL)
		return;
	va_start(ap, fmt);
	vsnprintf(t, sizeof(t), fmt, ap);
	va_end(ap);
	for (char *p = t; *p != '\0'; p++) {	/* parts of it can be the server's text */
		if ((unsigned char)*p < 0x20 || *p == 0x7f)
			*p = '?';
	}
	fn(t, ud);
}

static void nap_ms(int ms)
{
	struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };

	nanosleep(&ts, NULL);
}

// Bytes for the websocket key and masks: not secrets, only unlike each time
static void some_bytes(uint8_t *p, size_t n)
{
	static uint32_t s;
	int fd = open("/dev/urandom", O_RDONLY);
	size_t got = 0;

	if (fd >= 0) {
		const ssize_t r = read(fd, p, n);

		got = r > 0 ? (size_t)r : 0;
		close(fd);
	}
	if (s == 0)
		s = (uint32_t)clock_mono_ms() ^ (uint32_t)getpid() ^ 0x9e3779b9u;
	for (size_t i = got; i < n; i++) {
		s ^= s << 13;
		s ^= s >> 17;
		s ^= s << 5;
		p[i] = (uint8_t)s;
	}
}

static void base64(const uint8_t *in, size_t n, char *out)
{
	static const char C_B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t o = 0;

	for (size_t i = 0; i < n; i += 3) {
		const uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) |
			(i + 2 < n ? (uint32_t)in[i + 2] : 0);

		out[o++] = C_B64[(v >> 18) & 63];
		out[o++] = C_B64[(v >> 12) & 63];
		out[o++] = i + 1 < n ? C_B64[(v >> 6) & 63] : '=';
		out[o++] = i + 2 < n ? C_B64[v & 63] : '=';
	}
	out[o] = '\0';
}

// Upper case letters, digits and the characters in keep; the rest dropped
static void clean(char *dst, size_t n, const char *src, const char *keep)
{
	size_t k = 0;

	for (size_t i = 0; src != NULL && src[i] != '\0' && k + 1 < n; i++) {
		char c = src[i];

		if (c >= 'a' && c <= 'z')
			c = (char)(c - 'a' + 'A');
		if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c != '\0' && strchr(keep, c) != NULL))
			dst[k++] = c;
	}
	dst[k] = '\0';
}

//
// Socket
//

static bool send_all(int fd, const void *p, size_t n)
{
	const uint8_t *b = p;

	while (n > 0) {
		const ssize_t w = send(fd, b, n, C_SEND_FLAGS);

		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return false;
		b += w;
		n -= (size_t)w;
	}
	return true;
}

// One websocket frame from the client: FIN, masked as a client must
static bool ws_send(struct rep_conn *c, int opcode, const char *p, size_t n)
{
	uint8_t h[14];
	uint8_t mask[4];
	uint8_t buf[1024];
	size_t k = 0;

	if (n > sizeof(buf))
		return false;
	h[k++] = (uint8_t)(0x80 | opcode);
	if (n < 126) {
		h[k++] = (uint8_t)(0x80 | n);
	} else {
		h[k++] = 0x80 | 126;
		h[k++] = (uint8_t)(n >> 8);
		h[k++] = (uint8_t)n;
	}
	some_bytes(mask, sizeof(mask));
	memcpy(h + k, mask, 4);
	k += 4;
	for (size_t i = 0; i < n; i++)
		buf[i] = (uint8_t)p[i] ^ mask[i & 3];
	return send_all(c->fd, h, k) && send_all(c->fd, buf, n);
}

static bool ws_text(struct rep_conn *c, const char *s)
{
	return ws_send(c, 1, s, strlen(s));
}

// TCP to host:port, connect within the time-out
static int tcp_open(const char *hostport, char *err, size_t errn)
{
	char host[64];
	const char *port = C_PORT;
	char *colon;
	struct addrinfo hints;
	struct addrinfo *res = NULL;
	int fd = -1;
	int rc;

	snprintf(host, sizeof(host), "%s", hostport);
	colon = strchr(host, ':');
	if (colon != NULL) {
		*colon = '\0';
		port = colon + 1;
	}
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	rc = getaddrinfo(host, port, &hints, &res);
	if (rc != 0) {
		snprintf(err, errn, "%s: %s", host, gai_strerror(rc));
		return -1;
	}
	snprintf(err, errn, "%s: no address", host);
	for (struct addrinfo *a = res; a != NULL && fd < 0; a = a->ai_next) {
		struct pollfd pfd;
		int soerr = 0;
		socklen_t sl = sizeof(soerr);
		const int flags_fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);

		if (flags_fd < 0)
			continue;
		fd = flags_fd;
#ifdef SO_NOSIGPIPE
		{
			const int one = 1;

			setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
		}
#endif
		fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
		if (connect(fd, a->ai_addr, a->ai_addrlen) != 0 && errno != EINPROGRESS) {
			snprintf(err, errn, "%s: %s", host, strerror(errno));
			close(fd);
			fd = -1;
			continue;
		}
		pfd.fd = fd;
		pfd.events = POLLOUT;
		if (poll(&pfd, 1, C_CONNECT_MS) != 1 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl) != 0 || soerr != 0) {
			snprintf(err, errn, "%s: %s", host, soerr != 0 ? strerror(soerr) : "connect timed out");
			close(fd);
			fd = -1;
			continue;
		}
		fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) & ~O_NONBLOCK);
		{
			const struct timeval tv = { .tv_sec = C_SEND_MS / 1000 };

			setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
		}
	}
	freeaddrinfo(res);
	return fd;
}

// Reads what is there within ms; false on close or error
static bool fill(struct rep_conn *c, int ms)
{
	struct pollfd pfd = { c->fd, POLLIN, 0 };
	ssize_t r;

	if (poll(&pfd, 1, ms) <= 0)
		return true;
	if (c->rx_n >= sizeof(c->rx))
		return false;
	r = recv(c->fd, c->rx + c->rx_n, sizeof(c->rx) - c->rx_n, 0);
	if (r <= 0)
		return false;
	c->rx_n += (size_t)r;
	c->last_rx_ms = clock_mono_ms();
	return true;
}

static void consume(struct rep_conn *c, size_t n)
{
	memmove(c->rx, c->rx + n, c->rx_n - n);
	c->rx_n -= n;
}

// The HTTP upgrade to a websocket; what follows the headers stays in rx
static bool upgrade(struct rep_conn *c, char *err, size_t errn)
{
	uint8_t key[16];
	char key64[32];
	char req[512];
	char host[64];
	const int64_t until = clock_mono_ms() + C_CONNECT_MS;

	snprintf(host, sizeof(host), "%s", c->host);
	some_bytes(key, sizeof(key));
	base64(key, sizeof(key), key64);
	snprintf(req, sizeof(req),
		"GET /socket.io/?EIO=4&transport=websocket HTTP/1.1\r\n"
		"Host: %s\r\n"
		"Upgrade: websocket\r\n"
		"Connection: Upgrade\r\n"
		"Sec-WebSocket-Key: %s\r\n"
		"Sec-WebSocket-Version: 13\r\n"
		"User-Agent: libx6100_app\r\n"
		"\r\n", host, key64);
	if (!send_all(c->fd, req, strlen(req))) {
		snprintf(err, errn, "the request could not be sent");
		return false;
	}
	for (;;) {
		const uint8_t *end = NULL;

		for (size_t i = 0; i + 3 < c->rx_n; i++)
			if (memcmp(c->rx + i, "\r\n\r\n", 4) == 0) {
				end = c->rx + i + 4;
				break;
			}
		if (end != NULL) {
			if (c->rx_n < 12 || memcmp(c->rx, "HTTP/1.1 101", 12) != 0) {
				size_t l = 0;

				while (l < c->rx_n && l < 60 && c->rx[l] != '\r')
					l++;
				snprintf(err, errn, "no websocket: %.*s", (int)l, (const char *)c->rx);
				return false;
			}
			consume(c, (size_t)(end - c->rx));
			return true;
		}
		if (clock_mono_ms() > until || c->rx_n >= sizeof(c->rx)) {
			snprintf(err, errn, "no answer to the websocket request");
			return false;
		}
		if (!fill(c, 200)) {
			snprintf(err, errn, "closed during the websocket request");
			return false;
		}
	}
}

//
// Socket.io
//

// The value of "key":"..." in a small JSON text, or ""
static void json_str(const char *json, const char *key, char *out, size_t n)
{
	char pat[32];
	const char *p;
	size_t k = 0;

	out[0] = '\0';
	snprintf(pat, sizeof(pat), "\"%s\":\"", key);
	p = strstr(json, pat);
	if (p == NULL)
		return;
	p += strlen(pat);
	while (*p != '\0' && *p != '"' && k + 1 < n)
		out[k++] = *p++;
	out[k] = '\0';
}

static long json_num(const char *json, const char *key)
{
	char pat[32];
	const char *p;

	snprintf(pat, sizeof(pat), "\"%s\":", key);
	p = strstr(json, pat);
	return p != NULL ? strtol(p + strlen(pat), NULL, 10) : 0;
}

static bool send_auth(struct rep_conn *c)
{
	char sw[sizeof(G.software)];
	char ver[sizeof(G.software)];
	char j[512];
	size_t k = 0;

	pthread_mutex_lock(&G.lock);
	snprintf(sw, sizeof(sw), "%s", G.software);
	pthread_mutex_unlock(&G.lock);
	for (size_t i = 0; sw[i] != '\0' && k + 1 < sizeof(ver); i++)	/* only what is safe in a JSON string */
		if (sw[i] >= ' ' && sw[i] < 0x7f && sw[i] != '"' && sw[i] != '\\')
			ver[k++] = sw[i];
	ver[k] = '\0';
	snprintf(j, sizeof(j),
		"40{\"role\":\"report_wo\",\"callsign\":\"%s\",\"grid_square\":\"%s\",\"version\":\"%s\","
		"\"rx_only\":false,\"os\":\"%s\",\"protocol_version\":%d}",
		c->call, c->grid, ver,
#if defined(__ANDROID__)
		"android",
#elif defined(__APPLE__)
		"macos",
#else
		"linux",
#endif
		C_PROTOCOL);
	return ws_text(c, j);
}

// One complete text message: Engine.IO packet, inside it Socket.io. False to close
static bool on_message(struct rep_conn *c, const char *m, char *err, size_t errn)
{
	switch (m[0]) {
	case '0':	/* EIO open: timings, then ask for the default namespace with our identity */
	{
		const int64_t interval = json_num(m + 1, "pingInterval");
		const int64_t timeout = json_num(m + 1, "pingTimeout");

		// The server's numbers: use them only when they are plausible
		if (interval > 0 && interval <= C_PING_MAX_MS && timeout >= 0 && timeout <= C_PING_MAX_MS)
			c->ping_ms = interval + timeout;
		else
			c->ping_ms = 25000 + 20000;
		return send_auth(c);
	}
	case '2':	/* EIO ping */
		return ws_text(c, "3");
	case '1':	/* EIO close */
		snprintf(err, errn, "closed by the server");
		return false;
	case '4':	/* EIO message: Socket.io inside */
		if (m[1] == '1' || m[1] == '4') {	/* disconnected (refusal with a reason) or connect error */
			char why[80];

			json_str(m + 2, "message", why, sizeof(why));
			snprintf(err, errn, "refused%s%s", why[0] != '\0' ? ": " : "", why);
			return false;
		}
		if (m[1] == '2' && strstr(m + 2, "\"connection_successful\"") != NULL)
			c->ready = true;
		return true;
	default:
		return true;
	}
}

// Websocket frames out of rx; false to close
static bool frames(struct rep_conn *c, char *err, size_t errn)
{
	for (;;) {
		size_t h = 2;
		uint64_t len;
		bool masked;
		int op;
		bool fin;

		if (c->skip > 0) {
			const size_t n = c->rx_n < c->skip ? c->rx_n : (size_t)c->skip;

			consume(c, n);
			c->skip -= n;
			if (c->skip > 0)
				return true;
		}
		if (c->rx_n < 2)
			return true;
		fin = (c->rx[0] & 0x80) != 0;
		op = c->rx[0] & 0x0f;
		masked = (c->rx[1] & 0x80) != 0;
		len = c->rx[1] & 0x7f;
		if (len == 126) {
			if (c->rx_n < 4)
				return true;
			len = (uint64_t)c->rx[2] << 8 | c->rx[3];
			h = 4;
		} else if (len == 127) {
			if (c->rx_n < 10)
				return true;
			len = 0;
			for (int i = 0; i < 8; i++)
				len = len << 8 | c->rx[2 + i];
			h = 10;
		}
		if (masked)
			h += 4;
		if (c->rx_n < h)
			return true;
		if (len > C_MSG) {	/* a long message (another station's news): dropped */
			consume(c, h);
			c->skip = len;
			if (op == 1 || op == 0)
				c->msg_bad = !fin;
			continue;
		}
		if (c->rx_n < h + len)
			return true;
		{
			uint8_t *p = c->rx + h;

			if (masked)
				for (uint64_t i = 0; i < len; i++)
					p[i] ^= c->rx[h - 4 + (i & 3)];
			if (op == 8) {
				snprintf(err, errn, "closed by the server");
				return false;
			}
			if (op == 9 && !ws_send(c, 10, (const char *)p, (size_t)len))
				return false;
			if (op == 1 || op == 0) {
				if (op == 1) {
					c->msg_n = 0;
					c->msg_bad = false;
				}
				if (!c->msg_bad && c->msg_n + len <= C_MSG) {
					memcpy(c->msg + c->msg_n, p, (size_t)len);
					c->msg_n += (size_t)len;
				} else {
					c->msg_bad = true;
				}
				if (fin) {
					const bool bad = c->msg_bad;

					c->msg[c->msg_n] = '\0';
					c->msg_n = 0;
					c->msg_bad = false;
					if (!bad && !on_message(c, c->msg, err, errn))
						return false;
				}
			}
		}
		consume(c, h + (size_t)len);
	}
}

//
// The worker
//

static void conn_close(struct rep_conn *c)
{
	if (c->fd >= 0) {
		if (c->ready)
			ws_text(c, "41");	/* leave the namespace: off the list at once */
		close(c->fd);
	}
	memset(c, 0, sizeof(*c));
	c->fd = -1;
}

static bool conn_open(struct rep_conn *c, const char *host, const char *call, const char *grid, char *err, size_t errn)
{
	conn_close(c);
	snprintf(c->host, sizeof(c->host), "%s", host);
	snprintf(c->call, sizeof(c->call), "%s", call);
	snprintf(c->grid, sizeof(c->grid), "%s", grid);
	c->fd = tcp_open(host, err, errn);
	if (c->fd < 0)
		return false;
	c->last_rx_ms = clock_mono_ms();
	c->ping_ms = 25000 + 20000;
	if (!upgrade(c, err, errn)) {
		conn_close(c);
		return false;
	}
	return true;
}

// What changed since the server was told: sent now
static bool report(struct rep_conn *c, uint64_t hz, const char *sb, bool v2, bool tx, struct rx_report *q, int qn)
{
	char j[256];
	const int64_t now = clock_mono_ms();

	if (hz != 0 && (!c->sent_freq || hz != c->freq_hz || strcmp(sb, c->sideband) != 0)) {
		if (hz != c->pend_hz) {
			c->pend_hz = hz;
			c->pend_ms = now;
		}
		if (!c->sent_freq || now - c->pend_ms >= C_FREQ_STABLE_MS) {
			snprintf(j, sizeof(j), "42[\"freq_change\",{\"freq\":%llu,\"sideband\":\"%s\"}]",
				(unsigned long long)hz, sb);
			if (!ws_text(c, j))
				return false;
			c->sent_freq = true;
			c->freq_hz = hz;
			snprintf(c->sideband, sizeof(c->sideband), "%s", sb);
		}
	}
	if (!c->sent_tx || v2 != c->v2 || tx != c->tx) {
		snprintf(j, sizeof(j), "42[\"tx_report\",{\"mode\":\"%s\",\"transmitting\":%s}]",
			v2 ? "RADEV2" : "RADEV1", tx ? "true" : "false");
		if (!ws_text(c, j))
			return false;
		c->sent_tx = true;
		c->v2 = v2;
		c->tx = tx;
	}
	for (int i = 0; i < qn; i++) {
		snprintf(j, sizeof(j), "42[\"rx_report\",{\"callsign\":\"%s\",\"mode\":\"%s\",\"snr\":%d}]",
			q[i].call, q[i].v2 ? "RADEV2" : "RADEV1", q[i].snr);
		if (!ws_text(c, j))
			return false;
	}
	return true;
}

static void *worker(void *arg)
{
	static struct rep_conn c;
	int64_t retry_at = 0;
	bool was_on = false;

	(void)arg;
	memset(&c, 0, sizeof(c));
	c.fd = -1;
	for (;;) {
		char host[64];
		char call[16];
		char grid[9];
		char err[96] = "";
		uint64_t hz;
		char sb[4];
		bool want;
		bool v2;
		bool tx;
		struct rx_report q[C_RX_Q];
		int qn;

		pthread_mutex_lock(&G.lock);
		if (G.quit) {
			pthread_mutex_unlock(&G.lock);
			break;
		}
		want = G.want;
		snprintf(host, sizeof(host), "%s", G.host[0] != '\0' ? G.host : C_HOST);
		snprintf(call, sizeof(call), "%s", G.call);
		snprintf(grid, sizeof(grid), "%s", G.grid);
		hz = G.freq_hz;
		snprintf(sb, sizeof(sb), "%s", G.sideband);
		v2 = G.v2;
		tx = G.tx;
		qn = 0;
		if (c.ready) {	/* taken only when they can go */
			qn = G.rxq_n;
			memcpy(q, G.rxq, sizeof(q));
			G.rxq_n = 0;
		}
		pthread_mutex_unlock(&G.lock);

		if (!want) {
			if (c.fd >= 0) {
				conn_close(&c);
				rep_log("FreeDV Reporter: disconnected");
			}
			retry_at = 0;
			was_on = false;
			nap_ms(200);
			continue;
		}
		if (c.fd >= 0 && (strcmp(call, c.call) != 0 || strcmp(grid, c.grid) != 0 || strcmp(host, c.host) != 0)) {
			conn_close(&c);	/* a new identity: connected again with it */
			retry_at = 0;
		}
		if (c.fd < 0) {
			if (clock_mono_ms() < retry_at) {
				nap_ms(200);
				continue;
			}
			set_status(FDVR_CONNECTING, "REPORTER: connecting to %s", host);
			if (!conn_open(&c, host, call, grid, err, sizeof(err))) {
				set_status(FDVR_FAILED, "REPORTER: %s, again in %d s", err, C_RETRY_MS / 1000);
				rep_log("FreeDV Reporter: %s", err);
				retry_at = clock_mono_ms() + C_RETRY_MS;
				continue;
			}
		}
		if (!fill(&c, 200) || !frames(&c, err, sizeof(err)) ||
				clock_mono_ms() - c.last_rx_ms > c.ping_ms + C_PING_SLACK_MS ||
				(c.ready && !report(&c, hz, sb, v2, tx, q, qn))) {
			const bool refused = strncmp(err, "refused", 7) == 0;

			if (err[0] == '\0')
				snprintf(err, sizeof(err), "connection lost");
			conn_close(&c);
			set_status(FDVR_FAILED, "REPORTER: %s, again in %d s", err, (refused ? C_REFUSED_MS : C_RETRY_MS) / 1000);
			rep_log("FreeDV Reporter: %s", err);
			retry_at = clock_mono_ms() + (refused ? C_REFUSED_MS : C_RETRY_MS);
			was_on = false;
			continue;
		}
		if (c.ready && !was_on) {
			was_on = true;
			set_status(FDVR_ON, "REPORTER: on %s as %s in %s", host, call, grid);
			rep_log("FreeDV Reporter: on %s as %s in %s", host, call, grid);
		}
	}
	conn_close(&c);
	return NULL;
}

//
// Main thread
//

static void start_thread(void)
{
	if (G.started)
		return;
	G.quit = false;		// still set from an earlier fdvr_shutdown()
	if (pthread_create(&G.thread, NULL, worker, NULL) == 0)
		G.started = true;
}

void fdvr_set_enabled(bool on)
{
	pthread_mutex_lock(&G.lock);
	G.enabled = on;
	pthread_mutex_unlock(&G.lock);
	if (on)
		start_thread();
}

bool fdvr_enabled(void)
{
	bool on;

	pthread_mutex_lock(&G.lock);
	on = G.enabled;
	pthread_mutex_unlock(&G.lock);
	return on;
}

void fdvr_set_grid(const char *grid)
{
	pthread_mutex_lock(&G.lock);
	dv_locator_text(grid != NULL ? grid : "", G.grid, sizeof(G.grid));	/* JO22ma, as it is written */
	pthread_mutex_unlock(&G.lock);
}

void fdvr_set_host(const char *host)
{
	pthread_mutex_lock(&G.lock);
	snprintf(G.host, sizeof(G.host), "%s", host != NULL ? host : "");
	pthread_mutex_unlock(&G.lock);
}

void fdvr_set_software(const char *software)
{
	pthread_mutex_lock(&G.lock);
	snprintf(G.software, sizeof(G.software), "%s", software != NULL && software[0] != '\0' ? software : "libx6100_app");
	pthread_mutex_unlock(&G.lock);
}

void fdvr_set_log(void (*log)(const char *msg, void *ud), void *ud)
{
	pthread_mutex_lock(&G.lock);
	G.log = log;
	G.log_ud = ud;
	pthread_mutex_unlock(&G.lock);
}

void fdvr_update(uint64_t hz, const char *sideband)
{
	struct fdv_status fs;
	char call[16];
	const char *sb = sideband != NULL && (strcmp(sideband, "USB") == 0 || strcmp(sideband, "LSB") == 0) ? sideband : "";

	fdv_get(&fs);
	clean(call, sizeof(call), fdv_callsign(), "/");
	if (!fs.running)
		hz = 0;

	pthread_mutex_lock(&G.lock);
	// Listed only with a rig that is heard (2026-12-26): before, RECEIVE alone was enough, so a
	// station without a rig was listed with no frequency, and after a disconnect with the last
	G.want = G.enabled && fs.running && call[0] != '\0' && strlen(G.grid) >= 4 && hz != 0;
	snprintf(G.call, sizeof(G.call), "%s", call);
	G.freq_hz = hz;
	snprintf(G.sideband, sizeof(G.sideband), "%s", sb);
	G.v2 = fs.v2;
	G.tx = fs.tx;
	// A call sign decoded since the last pass: an rx report with its SNR
	if (!G.calls_init || !fs.running) {
		G.calls_seen = fs.calls;
		G.calls_init = true;
	} else if (fs.calls != G.calls_seen) {
		G.calls_seen = fs.calls;
		if (G.want && fs.callsign[0] != '\0') {
			struct rx_report *r;

			if (G.rxq_n == C_RX_Q) {	/* full: the oldest goes */
				memmove(G.rxq, G.rxq + 1, sizeof(G.rxq[0]) * (C_RX_Q - 1));
				G.rxq_n--;
			}
			r = &G.rxq[G.rxq_n++];
			clean(r->call, sizeof(r->call), fs.callsign, "/");
			r->snr = (int)(fs.snr_db + (fs.snr_db < 0 ? -0.5f : 0.5f));
			r->v2 = fs.v2;
		}
	}
	if (!G.enabled) {
		G.st.state = FDVR_OFF;
		snprintf(G.st.note, sizeof(G.st.note), "REPORTER off: qso.freedv.org does not list this station");
	} else if (!G.want) {
		G.st.state = FDVR_IDLE;
		snprintf(G.st.note, sizeof(G.st.note), "REPORTER: waiting for %s",
			call[0] == '\0' ? "MY CALL" : strlen(G.grid) < 4 ? "GRID (4 to 8 characters)" :
			!fs.running ? "RECEIVE" : "the rig (not connected)");
		G.rxq_n = 0;
	} else if (G.st.state == FDVR_OFF || G.st.state == FDVR_IDLE) {
		G.st.state = FDVR_CONNECTING;
		snprintf(G.st.note, sizeof(G.st.note), "REPORTER: connecting");
	}
	pthread_mutex_unlock(&G.lock);
}

void fdvr_get(struct fdvr_status *s)
{
	pthread_mutex_lock(&G.lock);
	*s = G.st;
	pthread_mutex_unlock(&G.lock);
}

void fdvr_shutdown(void)
{
	if (!G.started)
		return;
	pthread_mutex_lock(&G.lock);
	G.quit = true;
	pthread_mutex_unlock(&G.lock);
	pthread_join(G.thread, NULL);
	G.started = false;
}
