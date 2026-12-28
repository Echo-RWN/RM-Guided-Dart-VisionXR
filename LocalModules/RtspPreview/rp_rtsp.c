#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "rp_rtsp.h"

#define RP_RTSP_MAX_HEADER 4096
#define RP_RTP_PAYLOAD_MAX 1400
#define RP_RTSP_MAX_CLIENTS 4
#define RP_RTSP_SEND_WAIT_MS 5

typedef struct {
	int fd;
	char req[RP_RTSP_MAX_HEADER * 2];
	size_t req_len;
	int playing;
	int need_params;
	int meta_enabled;
} RTSPClient;

static int g_listen_fd = -1;
static RTSPClient g_clients[RP_RTSP_MAX_CLIENTS];
static RPConfig g_cfg;
static int g_sps_len = 0;
static int g_pps_len = 0;
static uint8_t g_sps[1024];
static uint8_t g_pps[1024];

static uint16_t g_rtp_seq = 0;
static uint32_t g_rtp_ssrc = 0x12345678;
static uint32_t g_rtp_ts = 0;

static const char *b64_chars =
	"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void base64_encode(const uint8_t *in, int len, char *out, size_t out_size)
{
	int i = 0, o = 0;

	while (i + 2 < len && o + 4 < (int)out_size) {
		uint32_t v = (in[i] << 16) | (in[i + 1] << 8) | in[i + 2];
		out[o++] = b64_chars[(v >> 18) & 0x3f];
		out[o++] = b64_chars[(v >> 12) & 0x3f];
		out[o++] = b64_chars[(v >> 6) & 0x3f];
		out[o++] = b64_chars[v & 0x3f];
		i += 3;
	}
	if (i + 1 == len && o + 4 < (int)out_size) {
		uint32_t v = in[i] << 16;
		out[o++] = b64_chars[(v >> 18) & 0x3f];
		out[o++] = b64_chars[(v >> 12) & 0x3f];
		out[o++] = '=';
		out[o++] = '=';
		i++;
	} else if (i + 2 == len && o + 4 < (int)out_size) {
		uint32_t v = (in[i] << 16) | (in[i + 1] << 8);
		out[o++] = b64_chars[(v >> 18) & 0x3f];
		out[o++] = b64_chars[(v >> 12) & 0x3f];
		out[o++] = b64_chars[(v >> 6) & 0x3f];
		out[o++] = '=';
		i += 2;
	}
	out[o] = '\0';
}

/* 0: sent, -1: fatal, -2: would block (caller drops this packet). */
static int send_all(int fd, const void *buf, size_t len)
{
	const uint8_t *p = buf;
	size_t left = len;

	while (left) {
		ssize_t n = send(fd, p, left, MSG_NOSIGNAL);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			if (errno == EAGAIN || errno == EWOULDBLOCK) {
				struct pollfd pfd;
				pfd.fd = fd;
				pfd.events = POLLOUT;
				pfd.revents = 0;
				if (poll(&pfd, 1, RP_RTSP_SEND_WAIT_MS) > 0 &&
				    (pfd.revents & POLLOUT))
					continue;
				return -2;
			}
			return -1;
		}
		if (n == 0)
			return -1;
		p += n;
		left -= (size_t)n;
	}
	return 0;
}

static void send_reply(int fd, int code, const char *reason, const char *cseq,
                       const char *extra_header, const char *body)
{
	char hdr[2048];
	int n;
	size_t body_len = body ? strlen(body) : 0;

	n = snprintf(hdr, sizeof(hdr),
	             "RTSP/1.0 %d %s\r\n"
	             "CSeq: %s\r\n"
	             "Server: RP-LightRTSP\r\n"
	             "%s"
	             "Content-Length: %zu\r\n"
	             "\r\n",
	             code, reason, cseq ? cseq : "0",
	             extra_header ? extra_header : "", body_len);
	if (n < 0 || (size_t)n >= sizeof(hdr))
		return;
	send_all(fd, hdr, strlen(hdr));
	if (body && body_len)
		send_all(fd, body, body_len);
}

static void close_client(RTSPClient *c)
{
	int fd = c->fd;

	if (fd >= 0) {
		close(fd);
		printf("[rtsp] client disconnected\n");
	}
	c->fd = -1;
	c->req_len = 0;
	c->playing = 0;
	c->need_params = 0;
	c->meta_enabled = 0;
}

static void send_sdp(int fd, const char *cseq)
{
	char sps_b64[2048];
	char pps_b64[2048];
	char fmtp[8192];
	char sdp[16384];
	char extra[8192];
	char profile[16] = "42e01f";

	if (g_sps_len > 3)
		snprintf(profile, sizeof(profile), "%02x%02x%02x",
		         g_sps[1], g_sps[2], g_sps[3]);

	if (g_sps_len > 3 && g_pps_len > 3) {
		base64_encode(g_sps, g_sps_len, sps_b64, sizeof(sps_b64));
		base64_encode(g_pps, g_pps_len, pps_b64, sizeof(pps_b64));
		snprintf(fmtp, sizeof(fmtp),
		         "packetization-mode=1;profile-level-id=%s;sprop-parameter-sets=%s,%s",
		         profile, sps_b64, pps_b64);
	} else {
		/* The encoder may not have produced SPS/PPS yet. Do not emit an
		 * empty sprop-parameter-sets; the packets are sent after PLAY. */
		snprintf(fmtp, sizeof(fmtp),
		         "packetization-mode=1;profile-level-id=%s", profile);
	}

	snprintf(sdp, sizeof(sdp),
	         "v=0\r\n"
	         "o=- 0 0 IN IP4 127.0.0.1\r\n"
	         "s=RP Lightweight Preview\r\n"
	         "c=IN IP4 0.0.0.0\r\n"
	         "t=0 0\r\n"
	         "m=video 0 RTP/AVP 96\r\n"
	         "a=rtpmap:96 H264/90000\r\n"
	         "a=fmtp:96 %s\r\n"
	         "a=control:rtsp://0.0.0.0:%u%s/track0\r\n"
	         "m=application 0 RTP/AVP 98\r\n"
	         "a=rtpmap:98 vnd.onvif.metadata/90000\r\n"
	         "a=control:rtsp://0.0.0.0:%u%s/track1\r\n",
	         fmtp, g_cfg.rtsp_port, g_cfg.rtsp_path,
	         g_cfg.rtsp_port, g_cfg.rtsp_path);

	snprintf(extra, sizeof(extra),
	         "Content-Type: application/sdp\r\n"
	         "Content-Base: rtsp://0.0.0.0:%u%s\r\n",
	         g_cfg.rtsp_port, g_cfg.rtsp_path);
	send_reply(fd, 200, "OK", cseq, extra, sdp);
}

static const char *find_cseq(const char *s, const char *key)
{
	size_t i;

	if (!s || !key)
		return NULL;
	for (i = 0; s[i]; i++) {
		size_t j = 0;
		while (s[i + j] && key[j]) {
			char a = s[i + j];
			char b = key[j];
			if (a >= 'A' && a <= 'Z')
				a += 'a' - 'A';
			if (b >= 'A' && b <= 'Z')
				b += 'a' - 'A';
			if (a != b)
				break;
			j++;
		}
		if (!key[j])
			return s + i;
	}
	return NULL;
}

static void get_cseq(const char *req, char *out, size_t out_size)
{
	const char *p = find_cseq(req, "CSeq:");

	out[0] = '\0';
	if (!p)
		return;
	p += 5;
	while (*p == ' ' || *p == '\t')
		p++;
	while (*p && *p != '\r' && *p != '\n' && out_size > 1) {
		*out++ = *p++;
		out_size--;
	}
	*out = '\0';
}

static void handle_request(RTSPClient *c, const char *req)
{
	char method[32] = {0};
	char uri[256] = {0};
	char cseq[32] = {0};
	char extra[512];
	int fd = c->fd;

	if (sscanf(req, "%31s %255s", method, uri) < 1) {
		send_reply(fd, 400, "Bad Request", NULL, NULL, NULL);
		return;
	}
	get_cseq(req, cseq, sizeof(cseq));

	if (!strcmp(method, "OPTIONS")) {
		send_reply(fd, 200, "OK", cseq,
		           "Public: OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN, GET_PARAMETER\r\n",
		           NULL);
	} else if (!strcmp(method, "DESCRIBE")) {
		send_sdp(fd, cseq);
	} else if (!strcmp(method, "SETUP")) {
		/* Keep legacy single-track clients (gst-play, ffmpeg, dart-rec) on
		 * interleaved=0-1; only dxmeteor's track1 SETUP gets 2-3. */
		const char *ch = strstr(uri, "track1") ? "2-3" : "0-1";
		/* Mark metadata-enabled on the client's SETUP of track1; dxmeteor
		 * SETUPs track0 then track1 on the same TCP connection. */
		if (ch[0] == '2')
			c->meta_enabled = 1;
		snprintf(extra, sizeof(extra),
		         "Transport: RTP/AVP/TCP;unicast;interleaved=%s;ssrc=%08x\r\n"
		         "Session: 1;timeout=60\r\n",
		         ch, g_rtp_ssrc);
		send_reply(fd, 200, "OK", cseq, extra, NULL);
	} else if (!strcmp(method, "PLAY")) {
		c->playing = 1;
		c->need_params = 1;
		snprintf(extra, sizeof(extra),
		         "Session: 1;timeout=60\r\n"
		         "RTP-Info: url=rtsp://0.0.0.0:%u%s/track0;seq=%u;rtptime=%u\r\n",
		         g_cfg.rtsp_port, g_cfg.rtsp_path, g_rtp_seq, g_rtp_ts);
		send_reply(fd, 200, "OK", cseq, extra, NULL);
	} else if (!strcmp(method, "TEARDOWN")) {
		send_reply(fd, 200, "OK", cseq, "Session: 1;timeout=60\r\n", NULL);
		close_client(c);
	} else if (!strcmp(method, "GET_PARAMETER")) {
		send_reply(fd, 200, "OK", cseq, NULL, NULL);
	} else {
		send_reply(fd, 501, "Not Implemented", cseq, NULL, NULL);
	}
}

static void process_requests(RTSPClient *c)
{
	char *end;

	while (c->req_len) {
		size_t used, left;

		end = strstr(c->req, "\r\n\r\n");
		if (!end)
			return;
		*end = '\0';
		handle_request(c, c->req);
		if (c->fd < 0)
			return;
		used = (size_t)(end - c->req) + 4;
		left = c->req_len - used;
		if (left)
			memmove(c->req, c->req + used, left);
		c->req_len = left;
		c->req[c->req_len] = '\0';
	}
}

static void rtp_send(RTSPClient *c, uint8_t channel, uint8_t pt,
                     const uint8_t *payload, size_t len, int marker)
{
	uint8_t pkt[2048];
	size_t off = 0;
	struct pollfd pfd;
	int ret;

	if (!c || !c->playing || c->fd < 0 || len > sizeof(pkt) - 16)
		return;

	pfd.fd = c->fd;
	pfd.events = POLLOUT;
	pfd.revents = 0;
	if (poll(&pfd, 1, 0) <= 0 || !(pfd.revents & POLLOUT))
		return;

	pkt[off++] = '$';
	pkt[off++] = channel;
	pkt[off++] = (uint8_t)((len + 12) >> 8);
	pkt[off++] = (uint8_t)(len + 12);

	pkt[off++] = 0x80;
	pkt[off++] = (uint8_t)(pt | (marker ? 0x80 : 0));
	pkt[off++] = (uint8_t)(g_rtp_seq >> 8);
	pkt[off++] = (uint8_t)g_rtp_seq++;
	pkt[off++] = (uint8_t)(g_rtp_ts >> 24);
	pkt[off++] = (uint8_t)(g_rtp_ts >> 16);
	pkt[off++] = (uint8_t)(g_rtp_ts >> 8);
	pkt[off++] = (uint8_t)g_rtp_ts;
	pkt[off++] = (uint8_t)(g_rtp_ssrc >> 24);
	pkt[off++] = (uint8_t)(g_rtp_ssrc >> 16);
	pkt[off++] = (uint8_t)(g_rtp_ssrc >> 8);
	pkt[off++] = (uint8_t)g_rtp_ssrc;
	memcpy(pkt + off, payload, len);
	off += len;

	ret = send_all(c->fd, pkt, off);
	if (ret == -1)
		close_client(c);
}

static void send_nal(RTSPClient *c, const uint8_t *nal, uint32_t len, int marker)
{
	uint8_t payload[RP_RTP_PAYLOAD_MAX];
	uint32_t pos;

	if (!nal || len < 2)
		return;

	if (len <= RP_RTP_PAYLOAD_MAX) {
		memcpy(payload, nal, len);
		rtp_send(c, 0, 96, payload, len, marker);
		return;
	}

	/* FU-A fragmentation for large NAL units. */
	pos = 1;
	while (pos < len) {
		uint32_t chunk = len - pos;
		int start = (pos == 1);
		int end;

		if (chunk > RP_RTP_PAYLOAD_MAX - 2)
			chunk = RP_RTP_PAYLOAD_MAX - 2;
		end = (pos + chunk >= len);

		payload[0] = (uint8_t)((nal[0] & 0xe0) | 28);
		payload[1] = (uint8_t)((start ? 0x80 : 0) | (end ? 0x40 : 0) |
		                       (nal[0] & 0x1f));
		memcpy(payload + 2, nal + pos, chunk);
		rtp_send(c, 0, 96, payload, chunk + 2, marker && end);
		pos += chunk;
	}
}

int rp_rtsp_init(const RPConfig *cfg)
{
	struct sockaddr_in addr;
	int opt = 1;
	int flags;
	int i;

	signal(SIGPIPE, SIG_IGN);
	g_cfg = *cfg;
	memset(g_clients, 0, sizeof(g_clients));
	for (i = 0; i < RP_RTSP_MAX_CLIENTS; i++)
		g_clients[i].fd = -1;

	g_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	if (g_listen_fd < 0) {
		perror("[rtsp] socket");
		return -1;
	}
	setsockopt(g_listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_ANY);
	addr.sin_port = htons(cfg->rtsp_port);

	if (bind(g_listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		perror("[rtsp] bind");
		close(g_listen_fd);
		g_listen_fd = -1;
		return -1;
	}
	if (listen(g_listen_fd, 8) < 0) {
		perror("[rtsp] listen");
		close(g_listen_fd);
		g_listen_fd = -1;
		return -1;
	}

	flags = fcntl(g_listen_fd, F_GETFL, 0);
	fcntl(g_listen_fd, F_SETFL, flags | O_NONBLOCK);

	printf("[rtsp] listening rtsp://0.0.0.0:%u%s (max clients %d)\n",
	       cfg->rtsp_port, cfg->rtsp_path, RP_RTSP_MAX_CLIENTS);
	return 0;
}

void rp_rtsp_poll(void)
{
	struct pollfd fds[RP_RTSP_MAX_CLIENTS + 1];
	RTSPClient *clients[RP_RTSP_MAX_CLIENTS];
	int nfds = 0;
	int i;

	if (g_listen_fd < 0)
		return;

	fds[nfds].fd = g_listen_fd;
	fds[nfds].events = POLLIN;
	fds[nfds].revents = 0;
	nfds++;

	for (i = 0; i < RP_RTSP_MAX_CLIENTS; i++) {
		if (g_clients[i].fd < 0)
			continue;
		clients[nfds - 1] = &g_clients[i];
		fds[nfds].fd = g_clients[i].fd;
		fds[nfds].events = POLLIN | POLLERR | POLLHUP;
		fds[nfds].revents = 0;
		nfds++;
	}

	if (poll(fds, nfds, 0) <= 0)
		return;

	if (fds[0].revents & POLLIN) {
		int fd = accept(g_listen_fd, NULL, NULL);
		if (fd >= 0) {
			int slot = -1;
			for (i = 0; i < RP_RTSP_MAX_CLIENTS; i++) {
				if (g_clients[i].fd < 0) {
					slot = i;
					break;
				}
			}
			if (slot < 0) {
				static const char busy[] =
					"RTSP/1.0 503 Service Unavailable\r\n"
					"Content-Length: 0\r\n\r\n";
				send(fd, busy, sizeof(busy) - 1, MSG_NOSIGNAL);
				close(fd);
			} else {
				int flags = fcntl(fd, F_GETFL, 0);
				fcntl(fd, F_SETFL, flags | O_NONBLOCK);
				memset(&g_clients[slot], 0, sizeof(g_clients[slot]));
				g_clients[slot].fd = fd;
				printf("[rtsp] client connected (%d active)\n", slot + 1);
			}
		}
	}

	for (i = 1; i < nfds; i++) {
		RTSPClient *c = clients[i - 1];

		if (!fds[i].revents || c->fd < 0)
			continue;
		if (fds[i].revents & POLLIN) {
			char buf[2048];
			ssize_t n = recv(c->fd, buf, sizeof(buf), 0);
			if (n > 0) {
				if (c->req_len + (size_t)n < sizeof(c->req)) {
					memcpy(c->req + c->req_len, buf, (size_t)n);
					c->req_len += (size_t)n;
					c->req[c->req_len] = '\0';
					process_requests(c);
				} else {
					c->req_len = 0;
					c->req[0] = '\0';
				}
			} else if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
				close_client(c);
			}
		} else if (fds[i].revents & (POLLERR | POLLHUP)) {
			close_client(c);
		}
	}
}

int rp_rtsp_push_h264(const RPH264Nal *nal)
{
	const uint8_t *data = nal->data;
	uint32_t len = nal->len;
	uint8_t type;
	int i;

	if (!data || len < 2)
		return 0;

	/* Strip Annex-B start code if present. */
	if (len >= 3 && data[0] == 0 && data[1] == 0 && data[2] == 1) {
		data += 3;
		len -= 3;
	} else if (len >= 4 && data[0] == 0 && data[1] == 0 && data[2] == 0 && data[3] == 1) {
		data += 4;
		len -= 4;
	}
	if (len < 2)
		return 0;

	/* Anchor the 90 kHz RTP clock to the frame's real PTS (u64PTS/1000 ms
	 * * 90). All NALs of one access unit share pts_ms, so setting this on
	 * every call keeps the whole frame (and its metadata) on one timestamp.
	 * Incrementing by a fixed 90000/fps per frame assumed a constant frame
	 * rate; the real encoder rate fluctuates (~30.8 vs configured 30), so the
	 * RTP clock drifted from wall time and the player's jitterbuffer
	 * accumulated latency over time. */
	g_rtp_ts = (uint32_t)((uint64_t)nal->pts_ms * 90ULL);

	type = data[0] & 0x1f;
	if (type == 7 && len <= sizeof(g_sps)) {
		memcpy(g_sps, data, len);
		g_sps_len = (int)len;
	} else if (type == 8 && len <= sizeof(g_pps)) {
		memcpy(g_pps, data, len);
		g_pps_len = (int)len;
	}

	for (i = 0; i < RP_RTSP_MAX_CLIENTS; i++) {
		RTSPClient *c = &g_clients[i];

		if (!c->playing || c->fd < 0)
			continue;
		if (c->need_params) {
			if (g_sps_len)
				send_nal(c, g_sps, g_sps_len, 0);
			if (g_pps_len)
				send_nal(c, g_pps, g_pps_len, 0);
			c->need_params = 0;
		}
		send_nal(c, data, len, nal->frame_end);
		if (nal->frame_end && nal->meta_json && nal->meta_len > 0 &&
		    c->meta_enabled) {
			/* Same RTP timestamp as this access unit; sent after the last
			 * video NAL so dxmeteor can link metadata by timestamp. */
			rtp_send(c, 2, 98, nal->meta_json, nal->meta_len, 1);
		}
	}

	return 0;
}

void rp_rtsp_deinit(void)
{
	int i;

	for (i = 0; i < RP_RTSP_MAX_CLIENTS; i++)
		close_client(&g_clients[i]);
	if (g_listen_fd >= 0) {
		close(g_listen_fd);
		g_listen_fd = -1;
	}
	printf("[rtsp] deinit OK\n");
}
