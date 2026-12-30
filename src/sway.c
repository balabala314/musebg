#include "sway.h"
#include "log.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define IPC_MAGIC "i3-ipc"
#define IPC_HEADER_SIZE 14
#define IPC_MAX_PAYLOAD (4u * 1024u * 1024u)
#define SWAY_RETRY_MS 2000
#define SWAY_QUERY_DEBOUNCE_MS 15

enum ipc_type {
	IPC_GET_WORKSPACES = 1,
	IPC_SUBSCRIBE = 2,
	IPC_EVENT_BIT = 0x80000000u,
};

struct sway_monitor {
	int fd;
	bool connected;
	int64_t retry_at_ms;
	int64_t query_at_ms;
	bool tiled;

	uint8_t *rx;
	size_t rx_len;
	size_t rx_cap;
};

struct json_cursor {
	const char *p;
	const char *end;
};

static void json_skip_ws(struct json_cursor *c) {
	while (c->p < c->end) {
		char ch = *c->p;
		if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
			c->p++;
		} else {
			break;
		}
	}
}

static bool json_skip_string(struct json_cursor *c) {
	if (c->p >= c->end || *c->p != '"') {
		return false;
	}
	c->p++;
	while (c->p < c->end) {
		char ch = *c->p++;
		if (ch == '\\') {
			if (c->p >= c->end) {
				return false;
			}
			c->p++;
		} else if (ch == '"') {
			return true;
		}
	}
	return false;
}

static bool json_skip_value(struct json_cursor *c) {
	json_skip_ws(c);
	if (c->p >= c->end) {
		return false;
	}
	char ch = *c->p;
	if (ch == '"') {
		return json_skip_string(c);
	}
	if (ch == '{' || ch == '[') {
		char open = ch;
		char close = ch == '{' ? '}' : ']';
		int depth = 0;
		while (c->p < c->end) {
			char cur = *c->p;
			if (cur == '"') {
				if (!json_skip_string(c)) {
					return false;
				}
				continue;
			}
			c->p++;
			if (cur == open) {
				depth++;
			} else if (cur == close) {
				depth--;
				if (depth == 0) {
					return true;
				}
			}
		}
		return false;
	}
	const char *start = c->p;
	while (c->p < c->end) {
		char cur = *c->p;
		if (cur == ',' || cur == '}' || cur == ']' || cur == ' ' ||
				cur == '\t' || cur == '\r' || cur == '\n') {
			break;
		}
		c->p++;
	}
	return c->p > start;
}

static bool json_parse_key(struct json_cursor *c, char *out, size_t cap) {
	if (c->p >= c->end || *c->p != '"') {
		return false;
	}
	c->p++;
	size_t len = 0;
	while (c->p < c->end) {
		char ch = *c->p++;
		if (ch == '"') {
			if (cap > 0) {
				out[len < cap ? len : cap - 1] = '\0';
			}
			return true;
		}
		if (ch == '\\') {
			if (c->p >= c->end) {
				return false;
			}
			ch = *c->p++;
		}
		if (len + 1 < cap) {
			out[len++] = ch;
		}
	}
	return false;
}

/*
 * Read a JSON string and report whether it contains anything other than empty
 * layout containers sway uses in a workspace representation ("H[]", "V[]",
 * "T[]", "S[]", nested empty containers and whitespace). A floating-only
 * workspace reports e.g. "H[]"; a bare layout letter inside brackets (e.g.
 * "H[V]") is treated as a window name.
 */
static bool json_parse_representation(struct json_cursor *c, bool *has_windows) {
	if (c->p + 4 <= c->end && memcmp(c->p, "null", 4) == 0) {
		c->p += 4;
		*has_windows = false;
		return true;
	}
	if (c->p >= c->end || *c->p != '"') {
		return false;
	}
	c->p++;
	bool content = false;
	bool expect_open = false;
	int depth = 0;
	while (c->p < c->end) {
		char ch = *c->p++;
		if (ch == '"') {
			if (depth != 0 || expect_open) {
				content = true;
			}
			*has_windows = content;
			return true;
		}
		if (ch == '\\') {
			if (c->p >= c->end) {
				return false;
			}
			c->p++;
			content = true;
			continue;
		}
		if (content) {
			continue;
		}
		if (expect_open) {
			if (ch == '[') {
				depth++;
				expect_open = false;
			} else {
				content = true;
			}
			continue;
		}
		if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
			continue;
		}
		if (ch == 'H' || ch == 'V' || ch == 'T' || ch == 'S') {
			expect_open = true;
		} else if (ch == ']' && depth > 0) {
			depth--;
		} else {
			content = true;
		}
	}
	return false;
}

static bool json_parse_event_change(const char *json, size_t len,
		char *out, size_t cap) {
	struct json_cursor c = { .p = json, .end = json + len };
	json_skip_ws(&c);
	if (c.p >= c.end || *c.p != '{') {
		return false;
	}
	c.p++;
	json_skip_ws(&c);
	if (c.p < c.end && *c.p == '}') {
		return false;
	}
	for (;;) {
		json_skip_ws(&c);
		char key[64];
		if (!json_parse_key(&c, key, sizeof(key))) {
			return false;
		}
		json_skip_ws(&c);
		if (c.p >= c.end || *c.p != ':') {
			return false;
		}
		c.p++;
		json_skip_ws(&c);
		if (strcmp(key, "change") == 0) {
			return json_parse_key(&c, out, cap);
		}
		if (!json_skip_value(&c)) {
			return false;
		}
		json_skip_ws(&c);
		if (c.p >= c.end) {
			return false;
		}
		if (*c.p == ',') {
			c.p++;
			continue;
		}
		return false;
	}
}

bool sway_event_relevant(uint32_t event, const char *json, size_t len) {
	if (event == SWAY_EVT_OUTPUT) {
		return true;
	}
	if (event != SWAY_EVT_WINDOW && event != SWAY_EVT_WORKSPACE) {
		return false;
	}
	char change[64];
	if (!json || !json_parse_event_change(json, len, change, sizeof(change))) {
		return true;
	}
	if (event == SWAY_EVT_WINDOW) {
		if (strcmp(change, "title") == 0 ||
				strcmp(change, "focus") == 0 ||
				strcmp(change, "urgent") == 0 ||
				strcmp(change, "mark") == 0 ||
				strcmp(change, "fullscreen_mode") == 0) {
			return false;
		}
		return true;
	}
	/* SWAY_EVT_WORKSPACE */
	if (strcmp(change, "rename") == 0 || strcmp(change, "urgent") == 0) {
		return false;
	}
	return true;
}

static bool parse_workspace(struct json_cursor *c, bool *has_tiled) {
	if (c->p >= c->end || *c->p != '{') {
		return false;
	}
	c->p++;
	bool visible = false;
	bool has_rep = false;
	bool rep_tiled = false;

	json_skip_ws(c);
	if (c->p < c->end && *c->p == '}') {
		c->p++;
		return true;
	}
	for (;;) {
		json_skip_ws(c);
		char key[64];
		if (!json_parse_key(c, key, sizeof(key))) {
			return false;
		}
		json_skip_ws(c);
		if (c->p >= c->end || *c->p != ':') {
			return false;
		}
		c->p++;
		json_skip_ws(c);
		if (strcmp(key, "visible") == 0) {
			if (c->p + 4 <= c->end && memcmp(c->p, "true", 4) == 0) {
				visible = true;
				c->p += 4;
			} else if (!json_skip_value(c)) {
				return false;
			}
		} else if (strcmp(key, "representation") == 0) {
			if (!json_parse_representation(c, &rep_tiled)) {
				return false;
			}
			has_rep = true;
		} else if (!json_skip_value(c)) {
			return false;
		}
		json_skip_ws(c);
		if (c->p >= c->end) {
			return false;
		}
		if (*c->p == ',') {
			c->p++;
			continue;
		}
		if (*c->p == '}') {
			c->p++;
			break;
		}
		return false;
	}
	if (visible && has_rep && rep_tiled) {
		*has_tiled = true;
	}
	return true;
}

bool sway_parse_workspaces(const char *json, size_t len, bool *has_tiled) {
	if (!json || !has_tiled) {
		return false;
	}
	struct json_cursor c = { .p = json, .end = json + len };
	bool tiled = false;
	json_skip_ws(&c);
	if (c.p >= c.end || *c.p != '[') {
		return false;
	}
	c.p++;
	json_skip_ws(&c);
	if (c.p < c.end && *c.p == ']') {
		*has_tiled = false;
		return true;
	}
	for (;;) {
		json_skip_ws(&c);
		if (c.p < c.end && *c.p == '{') {
			if (!parse_workspace(&c, &tiled)) {
				return false;
			}
		} else if (!json_skip_value(&c)) {
			return false;
		}
		json_skip_ws(&c);
		if (c.p < c.end && *c.p == ',') {
			c.p++;
			continue;
		}
		if (c.p < c.end && *c.p == ']') {
			c.p++;
			break;
		}
		return false;
	}
	*has_tiled = tiled;
	return true;
}

static bool sway_send(struct sway_monitor *m, uint32_t type, const char *payload) {
	uint32_t len = payload ? (uint32_t)strlen(payload) : 0;
	if (IPC_HEADER_SIZE + len > 256) {
		return false;
	}
	uint8_t buf[256];
	memcpy(buf, IPC_MAGIC, 6);
	memcpy(buf + 6, &len, sizeof(len));
	memcpy(buf + 10, &type, sizeof(type));
	if (len > 0) {
		memcpy(buf + IPC_HEADER_SIZE, payload, len);
	}
	size_t total = IPC_HEADER_SIZE + len;
	size_t off = 0;
	while (off < total) {
		ssize_t n = send(m->fd, buf + off, total - off, MSG_NOSIGNAL);
		if (n > 0) {
			off += (size_t)n;
			continue;
		}
		if (n < 0 && errno == EINTR) {
			continue;
		}
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			struct pollfd pfd = { .fd = m->fd, .events = POLLOUT };
			if (poll(&pfd, 1, 100) <= 0) {
				return false;
			}
			continue;
		}
		return false;
	}
	return true;
}

static void sway_disconnect(struct sway_monitor *m, int64_t now_ms) {
	if (m->fd >= 0) {
		close(m->fd);
	}
	m->fd = -1;
	m->connected = false;
	m->tiled = false;
	m->rx_len = 0;
	m->query_at_ms = 0;
	m->retry_at_ms = now_ms + SWAY_RETRY_MS;
}

static bool sway_connect(struct sway_monitor *m, int64_t now_ms) {
	const char *path = getenv("SWAYSOCK");
	if (!path || !*path) {
		m->retry_at_ms = INT64_MAX;
		return false;
	}
	struct sockaddr_un addr;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	if (strlen(path) >= sizeof(addr.sun_path)) {
		m->retry_at_ms = INT64_MAX;
		return false;
	}
	strcpy(addr.sun_path, path);

	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0) {
		m->retry_at_ms = now_ms + SWAY_RETRY_MS;
		return false;
	}
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		close(fd);
		m->retry_at_ms = now_ms + SWAY_RETRY_MS;
		return false;
	}
	int flags = fcntl(fd, F_GETFL, 0);
	if (flags >= 0) {
		fcntl(fd, F_SETFL, flags | O_NONBLOCK);
	}
	m->fd = fd;
	m->connected = true;
	m->tiled = false;
	m->rx_len = 0;
	m->query_at_ms = 0;

	if (!sway_send(m, IPC_SUBSCRIBE, "[\"window\",\"workspace\",\"output\"]") ||
			!sway_send(m, IPC_GET_WORKSPACES, NULL)) {
		sway_disconnect(m, now_ms);
		return false;
	}
	musebg_log(MUSEBG_LOG_DEBUG, "connected to sway IPC at %s", path);
	return true;
}

static bool sway_rx_reserve(struct sway_monitor *m, size_t extra) {
	if (m->rx_len + extra <= m->rx_cap) {
		return true;
	}
	size_t cap = m->rx_cap ? m->rx_cap : 4096;
	while (cap < m->rx_len + extra) {
		cap *= 2;
	}
	uint8_t *rx = realloc(m->rx, cap);
	if (!rx) {
		return false;
	}
	m->rx = rx;
	m->rx_cap = cap;
	return true;
}

static void sway_process_messages(struct sway_monitor *m, int64_t now_ms) {
	while (m->rx_len >= IPC_HEADER_SIZE) {
		if (memcmp(m->rx, IPC_MAGIC, 6) != 0) {
			sway_disconnect(m, now_ms);
			return;
		}
		uint32_t len = 0;
		uint32_t type = 0;
		memcpy(&len, m->rx + 6, sizeof(len));
		memcpy(&type, m->rx + 10, sizeof(type));
		if (len > IPC_MAX_PAYLOAD) {
			sway_disconnect(m, now_ms);
			return;
		}
		size_t total = IPC_HEADER_SIZE + (size_t)len;
		if (m->rx_len < total) {
			return;
		}
		const char *payload = (const char *)(m->rx + IPC_HEADER_SIZE);
		if (type & IPC_EVENT_BIT) {
			uint32_t event = type & ~IPC_EVENT_BIT;
			if (sway_event_relevant(event, payload, len)) {
				if (m->query_at_ms == 0) {
					m->query_at_ms = now_ms + SWAY_QUERY_DEBOUNCE_MS;
				}
			}
		} else if (type == IPC_GET_WORKSPACES) {
			bool tiled = false;
			if (sway_parse_workspaces(payload, len, &tiled)) {
				m->tiled = tiled;
			}
		}
		size_t remaining = m->rx_len - total;
		if (remaining > 0) {
			memmove(m->rx, m->rx + total, remaining);
		}
		m->rx_len = remaining;
	}
}

struct sway_monitor *sway_monitor_create(void) {
	struct sway_monitor *m = calloc(1, sizeof(*m));
	if (!m) {
		return NULL;
	}
	m->fd = -1;
	m->retry_at_ms = 0;
	return m;
}

void sway_monitor_destroy(struct sway_monitor *m) {
	if (!m) {
		return;
	}
	if (m->fd >= 0) {
		close(m->fd);
	}
	free(m->rx);
	free(m);
}

int sway_monitor_fd(const struct sway_monitor *m) {
	return m && m->fd >= 0 ? m->fd : -1;
}

bool sway_monitor_connected(const struct sway_monitor *m) {
	return m && m->connected;
}

bool sway_monitor_has_tiled(const struct sway_monitor *m) {
	return m && m->tiled;
}

int sway_monitor_timeout_ms(struct sway_monitor *m, int64_t now_ms) {
	if (!m) {
		return -1;
	}
	int64_t due = 0;
	if (!m->connected) {
		if (m->retry_at_ms == INT64_MAX) {
			return -1;
		}
		due = m->retry_at_ms;
	} else if (m->query_at_ms != 0) {
		due = m->query_at_ms;
	} else {
		return -1;
	}
	int64_t rem = due - now_ms;
	if (rem <= 0) {
		return 0;
	}
	if (rem > 3600000) {
		return -1;
	}
	return (int)rem;
}

void sway_monitor_tick(struct sway_monitor *m, int64_t now_ms) {
	if (!m) {
		return;
	}
	if (!m->connected) {
		if (m->retry_at_ms != INT64_MAX && now_ms >= m->retry_at_ms) {
			if (!sway_connect(m, now_ms)) {
				musebg_log(MUSEBG_LOG_DEBUG, "sway IPC unavailable (will retry)");
			}
		}
		return;
	}
	if (m->query_at_ms != 0 && now_ms >= m->query_at_ms) {
		m->query_at_ms = 0;
		if (!sway_send(m, IPC_GET_WORKSPACES, NULL)) {
			sway_disconnect(m, now_ms);
		}
	}
}

void sway_monitor_dispatch(struct sway_monitor *m, int64_t now_ms) {
	if (!m || !m->connected) {
		return;
	}
	uint8_t tmp[4096];
	for (;;) {
		ssize_t n = recv(m->fd, tmp, sizeof(tmp), 0);
		if (n > 0) {
			if (!sway_rx_reserve(m, (size_t)n)) {
				sway_disconnect(m, now_ms);
				return;
			}
			memcpy(m->rx + m->rx_len, tmp, (size_t)n);
			m->rx_len += (size_t)n;
			continue;
		}
		if (n < 0 && errno == EINTR) {
			continue;
		}
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
			break;
		}
		sway_disconnect(m, now_ms);
		return;
	}
	sway_process_messages(m, now_ms);
}
