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
	assert(!tiled("[]"));
	return 0;
}
