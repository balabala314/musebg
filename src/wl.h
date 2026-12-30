#ifndef MUSEBG_WL_H
#define MUSEBG_WL_H

#include <cairo.h>
#include <stdbool.h>
#include <stdint.h>
#include <wayland-client.h>

#include "wlr-layer-shell-unstable-v1-client-protocol.h"

struct shm_buffer {
	struct wl_buffer *buffer;
	cairo_surface_t *surface;
	cairo_t *cairo;
	void *data;
	size_t size;
	int pixel_width;
	int pixel_height;
	bool busy;
};

#define BUFFER_POOL_SIZE 3

struct buffer_pool {
	struct shm_buffer slots[BUFFER_POOL_SIZE];
	int pixel_width;
	int pixel_height;
	bool transparent;
	bool ready;
};

struct layer_surface_callbacks {
	void (*configure)(void *data, uint32_t width, uint32_t height, uint32_t serial);
	void (*closed)(void *data);
};

struct layer_surface {
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer_surface;
	struct wl_callback *frame_cb;
	void *data;
	const struct layer_surface_callbacks *callbacks;
	bool configured;
	uint32_t width;
	uint32_t height;
	uint32_t pending_serial;
	bool needs_ack;
	struct buffer_pool pool;
};

void buffer_pool_reset(struct buffer_pool *pool);
bool buffer_pool_prepare(struct buffer_pool *pool, int pixel_width, int pixel_height,
		bool transparent);
struct shm_buffer *buffer_pool_acquire(struct buffer_pool *pool, struct wl_shm *shm);
void shm_buffer_commit(struct shm_buffer *buf, struct wl_surface *surface);

bool layer_surface_create(struct layer_surface *ls, struct wl_compositor *compositor,
		struct zwlr_layer_shell_v1 *layer_shell, struct wl_output *wl_output,
		uint32_t layer, const char *namespace,
		uint32_t width, uint32_t height, uint32_t anchor, int32_t margin_top,
		int32_t margin_right, int32_t margin_bottom, int32_t margin_left,
		void *data, const struct layer_surface_callbacks *callbacks);
void layer_surface_ack(struct layer_surface *ls);
void layer_surface_request_frame(struct layer_surface *ls);
void layer_surface_destroy(struct layer_surface *ls);

#endif
