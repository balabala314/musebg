#ifndef MUSEBG_SWAY_H
#define MUSEBG_SWAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct sway_monitor;

struct sway_monitor *sway_monitor_create(void);
void sway_monitor_destroy(struct sway_monitor *monitor);

int sway_monitor_fd(const struct sway_monitor *monitor);
bool sway_monitor_connected(const struct sway_monitor *monitor);
bool sway_monitor_has_tiled(const struct sway_monitor *monitor);

int sway_monitor_timeout_ms(struct sway_monitor *monitor, int64_t now_ms);
void sway_monitor_tick(struct sway_monitor *monitor, int64_t now_ms);
void sway_monitor_dispatch(struct sway_monitor *monitor, int64_t now_ms);

enum sway_ipc_event {
	SWAY_EVT_WORKSPACE = 0,
	SWAY_EVT_OUTPUT = 1,
	SWAY_EVT_WINDOW = 3,
};

/*
 * Parse the JSON reply of sway's GET_WORKSPACES command and report whether any
 * visible workspace currently contains a tiled window. Exposed for tests.
 */
bool sway_parse_workspaces(const char *json, size_t len, bool *has_tiled);

/*
 * Report whether a subscribed sway IPC event can change whether a visible
 * workspace contains a tiled window. Exposed for tests.
 */
bool sway_event_relevant(uint32_t event, const char *json, size_t len);

#endif
