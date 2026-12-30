#include "wl.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

static int anonymous_shm_open(void) {
	int retries = 100;
	do {
		struct timespec ts;
		clock_gettime(CLOCK_MONOTONIC, &ts);
		pid_t pid = getpid();
		char name[64];
		snprintf(name, sizeof(name), "/musebg-%x-%x", (unsigned int)pid,
				(unsigned int)ts.tv_nsec);
		int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
		if (fd >= 0) {
			shm_unlink(name);
			return fd;
		}
		--retries;
	} while (retries > 0 && errno == EEXIST);
	return -1;
}

static void shm_buffer_release(void *data, struct wl_buffer *wl_buffer) {
	(void)wl_buffer;
	struct shm_buffer *buf = data;
	buf->busy = false;
}

static const struct wl_buffer_listener shm_buffer_listener = {
	.release = shm_buffer_release,
};

static void shm_buffer_destroy(struct shm_buffer *buf) {
	if (buf->buffer) {
		wl_buffer_destroy(buf->buffer);
	}
	if (buf->cairo) {
		cairo_destroy(buf->cairo);
	}
	if (buf->surface) {
		cairo_surface_destroy(buf->surface);
	}
	if (buf->data) {
		munmap(buf->data, buf->size);
	}
	memset(buf, 0, sizeof(*buf));
}

static bool shm_buffer_create(struct shm_buffer *buf, struct wl_shm *shm,
		int width, int height, bool transparent) {
	if (width <= 0 || height <= 0) {
		return false;
	}
	if ((size_t)width > (size_t)INT32_MAX / 4) {
		return false;
	}
	size_t stride = (size_t)width * 4;
	if ((size_t)height > (size_t)INT32_MAX / stride) {
		return false;
	}
	size_t size = stride * (size_t)height;
	int fd = anonymous_shm_open();
	if (fd < 0) {
		return false;
	}
	if (ftruncate(fd, (off_t)size) < 0) {
		close(fd);
		return false;
	}
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (data == MAP_FAILED) {
		close(fd);
		return false;
	}
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)size);
	if (!pool) {
		munmap(data, size);
		close(fd);
		return false;
	}
	uint32_t format = transparent ? WL_SHM_FORMAT_ARGB8888 : WL_SHM_FORMAT_XRGB8888;
	buf->buffer = wl_shm_pool_create_buffer(pool, 0, width, height, (int32_t)stride,
			format);
	wl_shm_pool_destroy(pool);
	close(fd);
	if (!buf->buffer) {
		munmap(data, size);
		return false;
	}
	buf->surface = cairo_image_surface_create_for_data(data,
			transparent ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24,
			width, height, (int)stride);
	if (!buf->surface || cairo_surface_status(buf->surface) != CAIRO_STATUS_SUCCESS) {
		if (buf->surface) {
			cairo_surface_destroy(buf->surface);
		}
		wl_buffer_destroy(buf->buffer);
		munmap(data, size);
		memset(buf, 0, sizeof(*buf));
		return false;
	}
	buf->cairo = cairo_create(buf->surface);
	if (!buf->cairo || cairo_status(buf->cairo) != CAIRO_STATUS_SUCCESS) {
		if (buf->cairo) {
			cairo_destroy(buf->cairo);
		}
		cairo_surface_destroy(buf->surface);
		wl_buffer_destroy(buf->buffer);
		munmap(data, size);
		memset(buf, 0, sizeof(*buf));
		return false;
	}
	buf->data = data;
	buf->size = size;
	buf->pixel_width = width;
	buf->pixel_height = height;
	buf->busy = false;
	wl_buffer_add_listener(buf->buffer, &shm_buffer_listener, buf);
	return true;
}

void buffer_pool_reset(struct buffer_pool *pool) {
	for (int i = 0; i < BUFFER_POOL_SIZE; i++) {
		shm_buffer_destroy(&pool->slots[i]);
	}
	pool->pixel_width = 0;
	pool->pixel_height = 0;
	pool->ready = false;
}

bool buffer_pool_prepare(struct buffer_pool *pool, int pixel_width, int pixel_height,
		bool transparent) {
	if (pixel_width <= 0 || pixel_height <= 0) {
		return false;
	}
	if (pool->ready && pool->pixel_width == pixel_width &&
			pool->pixel_height == pixel_height &&
			pool->transparent == transparent) {
		return true;
	}
	buffer_pool_reset(pool);
	pool->pixel_width = pixel_width;
	pool->pixel_height = pixel_height;
	pool->transparent = transparent;
	pool->ready = true;
	return true;
}

struct shm_buffer *buffer_pool_acquire(struct buffer_pool *pool, struct wl_shm *shm) {
	if (!pool->ready) {
		return NULL;
	}
	struct shm_buffer *buf = NULL;
	for (int i = 0; i < BUFFER_POOL_SIZE; i++) {
		if (!pool->slots[i].buffer) {
			if (!shm_buffer_create(&pool->slots[i], shm, pool->pixel_width,
						pool->pixel_height, pool->transparent)) {
				return NULL;
			}
		}
		if (!pool->slots[i].busy) {
			buf = &pool->slots[i];
			break;
		}
	}
	if (!buf) {
		return NULL;
	}
	/* Transparent buffers are cleared directly via memset; opaque buffers
	 * (wallpapers) are fully overwritten by the caller. */
	if (pool->transparent) {
		cairo_surface_flush(buf->surface);
		memset(buf->data, 0, buf->size);
		cairo_surface_mark_dirty(buf->surface);
	}
	cairo_t *cr = buf->cairo;
	cairo_identity_matrix(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	return buf;
}

void shm_buffer_commit(struct shm_buffer *buf, struct wl_surface *surface) {
	buf->busy = true;
	wl_surface_attach(surface, buf->buffer, 0, 0);
	if (wl_surface_get_version(surface) >= WL_SURFACE_DAMAGE_BUFFER_SINCE_VERSION) {
		wl_surface_damage_buffer(surface, 0, 0, buf->pixel_width, buf->pixel_height);
	} else {
		wl_surface_damage(surface, 0, 0, INT32_MAX, INT32_MAX);
	}
	wl_surface_commit(surface);
}

static void layer_surface_configure(void *data, struct zwlr_layer_surface_v1 *surface,
		uint32_t serial, uint32_t width, uint32_t height) {
	(void)surface;
	struct layer_surface *ls = data;
	ls->width = width;
	ls->height = height;
	ls->pending_serial = serial;
	ls->needs_ack = true;
	ls->configured = true;
	if (ls->callbacks && ls->callbacks->configure) {
		ls->callbacks->configure(ls->data, width, height, serial);
	}
}

static void layer_surface_closed(void *data, struct zwlr_layer_surface_v1 *surface) {
	(void)surface;
	struct layer_surface *ls = data;
	if (ls->callbacks && ls->callbacks->closed) {
		ls->callbacks->closed(ls->data);
	}
}

static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
	.configure = layer_surface_configure,
	.closed = layer_surface_closed,
};

bool layer_surface_create(struct layer_surface *ls, struct wl_compositor *compositor,
		struct zwlr_layer_shell_v1 *layer_shell, struct wl_output *wl_output,
		uint32_t layer, const char *namespace, uint32_t width, uint32_t height,
		uint32_t anchor, int32_t margin_top, int32_t margin_right,
		int32_t margin_bottom, int32_t margin_left, void *data,
		const struct layer_surface_callbacks *callbacks) {
	memset(ls, 0, sizeof(*ls));
	ls->data = data;
	ls->callbacks = callbacks;

	ls->surface = wl_compositor_create_surface(compositor);
	if (!ls->surface) {
		return false;
	}
	struct wl_region *region = wl_compositor_create_region(compositor);
	if (region) {
		wl_surface_set_input_region(ls->surface, region);
		wl_region_destroy(region);
	}

	ls->layer_surface = zwlr_layer_shell_v1_get_layer_surface(layer_shell,
			ls->surface, wl_output, layer, namespace);
	if (!ls->layer_surface) {
		wl_surface_destroy(ls->surface);
		ls->surface = NULL;
		return false;
	}

	zwlr_layer_surface_v1_set_size(ls->layer_surface, width, height);
	zwlr_layer_surface_v1_set_anchor(ls->layer_surface, anchor);
	if (margin_top || margin_right || margin_bottom || margin_left) {
		zwlr_layer_surface_v1_set_margin(ls->layer_surface, margin_top,
				margin_right, margin_bottom, margin_left);
	}
	zwlr_layer_surface_v1_set_exclusive_zone(ls->layer_surface, -1);
	zwlr_layer_surface_v1_add_listener(ls->layer_surface, &layer_surface_listener, ls);
	wl_surface_commit(ls->surface);
	return true;
}

static void layer_surface_frame_done(void *data, struct wl_callback *callback,
		uint32_t time) {
	(void)time;
	struct layer_surface *ls = data;
	wl_callback_destroy(callback);
	if (ls->frame_cb == callback) {
		ls->frame_cb = NULL;
	}
}

static const struct wl_callback_listener layer_surface_frame_listener = {
	.done = layer_surface_frame_done,
};

void layer_surface_request_frame(struct layer_surface *ls) {
	if (!ls || !ls->surface || ls->frame_cb) {
		return;
	}
	struct wl_callback *cb = wl_surface_frame(ls->surface);
	if (!cb) {
		return;
	}
	wl_callback_add_listener(cb, &layer_surface_frame_listener, ls);
	ls->frame_cb = cb;
}

void layer_surface_ack(struct layer_surface *ls) {
	if (ls->layer_surface && ls->needs_ack) {
		zwlr_layer_surface_v1_ack_configure(ls->layer_surface, ls->pending_serial);
		ls->needs_ack = false;
	}
}

void layer_surface_destroy(struct layer_surface *ls) {
	if (ls->frame_cb) {
		wl_callback_destroy(ls->frame_cb);
		ls->frame_cb = NULL;
	}
	buffer_pool_reset(&ls->pool);
	if (ls->layer_surface) {
		zwlr_layer_surface_v1_destroy(ls->layer_surface);
		ls->layer_surface = NULL;
	}
	if (ls->surface) {
		wl_surface_destroy(ls->surface);
		ls->surface = NULL;
	}
}
