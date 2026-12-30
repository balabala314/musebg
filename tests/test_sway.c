#include <assert.h>
#include <stdbool.h>
#include <string.h>

#include "sway.h"

static bool tiled(const char *json) {
	bool has_tiled = false;
	assert(sway_parse_workspaces(json, strlen(json), &has_tiled));
	return has_tiled;
}

int main(void) {
	/* Floating-only workspace reports an empty representation. */
	assert(!tiled("[{\"num\":3,\"visible\":true,\"representation\":\"H[]\","
			"\"focused\":false,\"nodes\":[],\"floating_nodes\":[{}]}]"));
	/* A tiled window in a visible workspace. */
	assert(tiled("[{\"num\":4,\"visible\":true,\"representation\":\"H[foot]\","
			"\"focused\":true}]"));
	/* Tiled windows on hidden workspaces must not hide cava. */
	assert(!tiled("[{\"num\":1,\"visible\":false,\"representation\":\"H[firefox]\","
			"\"focused\":false},"
			"{\"num\":3,\"visible\":true,\"representation\":\"V[]\","
			"\"focused\":true}]"));
	/* Nested containers with a window. */
	assert(tiled("[{\"num\":1,\"visible\":true,"
			"\"representation\":\"H[V[foot] firefox]\"}]"));
	/* Empty nested containers are still empty. */
	assert(!tiled("[{\"num\":1,\"visible\":true,"
			"\"representation\":\"H[V[]]\"}]"));
	/* Sway reports a JSON null representation for an empty workspace. */
	assert(!tiled("[{\"num\":4,\"visible\":false,"
			"\"representation\":\"H[firefox]\"},"
			"{\"num\":5,\"visible\":true,\"representation\":null,"
			"\"focused\":true}]"));
	/* Escaped quotes in window titles do not break parsing. */
	assert(tiled("[{\"num\":1,\"visible\":true,"
			"\"representation\":\"H[foo \\\"bar\\\"]\"}]"));
	/* Empty tabbed and stacked containers are also empty. */
	assert(!tiled("[{\"num\":1,\"visible\":true,\"representation\":\"T[]\"}]"));
	assert(!tiled("[{\"num\":1,\"visible\":true,\"representation\":\"S[]\"}]"));
	assert(!tiled("[{\"num\":1,\"visible\":true,"
			"\"representation\":\"H[T[] S[] V[]]\"}]"));
	/* A bare layout letter inside a container is a window name. */
	assert(tiled("[{\"num\":1,\"visible\":true,\"representation\":\"H[V]\"}]"));
	assert(tiled("[{\"num\":1,\"visible\":true,\"representation\":\"H[T]\"}]"));
	assert(tiled("[{\"num\":1,\"visible\":true,\"representation\":\"H[S]\"}]"));
	assert(tiled("[{\"num\":1,\"visible\":true,\"representation\":\"H\"}]"));
	/* Unbalanced or malformed container syntax falls back to tiled. */
	assert(tiled("[{\"num\":1,\"visible\":true,\"representation\":\"H[V[]\"}]"));
	assert(tiled("[{\"num\":1,\"visible\":true,\"representation\":\"H[[]\"}]"));
	/* Empty string representation has no tiled windows. */
	assert(!tiled("[{\"num\":1,\"visible\":true,\"representation\":\"\"}]"));
	assert(!tiled("[]"));

	/* Window events: ignore noisy changes that cannot affect tiling. */
	const char *evt_title = "{\"change\":\"title\",\"container\":{\"name\":\"vim\"}}";
	const char *evt_focus = "{\"change\":\"focus\"}";
	const char *evt_mark = "{\"change\":\"mark\"}";
	const char *evt_urgent = "{\"change\":\"urgent\"}";
	const char *evt_fs = "{\"change\":\"fullscreen_mode\"}";
	const char *evt_new = "{\"change\":\"new\"}";
	const char *evt_close = "{\"change\":\"close\"}";
	const char *evt_move = "{\"change\":\"move\"}";
	const char *evt_float = "{\"change\":\"floating\"}";
	assert(!sway_event_relevant(SWAY_EVT_WINDOW, evt_title, strlen(evt_title)));
	assert(!sway_event_relevant(SWAY_EVT_WINDOW, evt_focus, strlen(evt_focus)));
	assert(!sway_event_relevant(SWAY_EVT_WINDOW, evt_mark, strlen(evt_mark)));
	assert(!sway_event_relevant(SWAY_EVT_WINDOW, evt_urgent, strlen(evt_urgent)));
	assert(!sway_event_relevant(SWAY_EVT_WINDOW, evt_fs, strlen(evt_fs)));
	assert(sway_event_relevant(SWAY_EVT_WINDOW, evt_new, strlen(evt_new)));
	assert(sway_event_relevant(SWAY_EVT_WINDOW, evt_close, strlen(evt_close)));
	assert(sway_event_relevant(SWAY_EVT_WINDOW, evt_move, strlen(evt_move)));
	assert(sway_event_relevant(SWAY_EVT_WINDOW, evt_float, strlen(evt_float)));
	/* Unknown/malformed window event fails safe to true. */
	assert(sway_event_relevant(SWAY_EVT_WINDOW, "{}", 2));
	assert(sway_event_relevant(SWAY_EVT_WINDOW, "{\"change\":\"unknown\"}", 20));
	/* Workspace events: skip rename and urgent, keep focus/init/empty/move. */
	const char *ws_rename = "{\"change\":\"rename\"}";
	const char *ws_urgent = "{\"change\":\"urgent\"}";
	const char *ws_focus = "{\"change\":\"focus\"}";
	assert(!sway_event_relevant(SWAY_EVT_WORKSPACE, ws_rename, strlen(ws_rename)));
	assert(!sway_event_relevant(SWAY_EVT_WORKSPACE, ws_urgent, strlen(ws_urgent)));
	assert(sway_event_relevant(SWAY_EVT_WORKSPACE, ws_focus, strlen(ws_focus)));
	/* Output events always trigger a refresh. */
	assert(sway_event_relevant(SWAY_EVT_OUTPUT, "{}", 2));
	return 0;
}
