#include <ctype.h>
#include <errno.h>
#include <locale.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <cairo.h>
#include <wayland-client.h>

#include "audio.h"
#include "config.h"
#include "log.h"
#include "render.h"
#include "sway.h"
#include "widget.h"
#include "wl.h"

#ifndef MUSEBG_VERSION
#define MUSEBG_VERSION "0.1.0"
#endif

struct output;

struct musebg_state {
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct wl_list outputs;
	struct musebg_config config;
	struct musebg_host host;
	struct musebg_audio *audio;
	struct sway_monitor *sway;
	bool run;
};

struct output {
	struct musebg_state *state;
	struct wl_output *wl_output;
	uint32_t wl_name;
	char *name;
	char *identifier;
	int32_t scale;

	struct wallpaper_config *wallpaper;

	struct layer_surface bg;
	bool bg_configured;
	bool bg_dirty;
	int64_t bg_retry_at_ms;
	uint32_t width;
	uint32_t height;
	cairo_surface_t *bg_image;
	char *bg_image_path;

	bool widgets_created;
	struct wl_list widgets;
	bool closed;
	struct wl_list link;
};

static volatile sig_atomic_t stop_requested = 0;

static void handle_stop_signal(int sig) {
	(void)sig;
	stop_requested = 1;
}

static void install_signal_handlers(void) {
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = handle_stop_signal;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = 0;
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
}

static int64_t mono_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void paint_wallpaper(cairo_t *cr, struct wallpaper_config *wp,
		cairo_surface_t *image, int width, int height) {
	uint32_t color = 0x000000FF;
	if (wp && wp->has_color) {
		color = wp->color;
	}
	cairo_set_source_u32(cr, color);
	cairo_paint(cr);
	if (image) {
		enum bg_mode mode = (wp && wp->mode != BG_MODE_INVALID)
			? wp->mode : BG_MODE_STRETCH;
		musebg_render_image(cr, image, mode, width, height, 1.0);
	}
}

static void destroy_output_widgets(struct output *output) {
	struct widget_instance *wi, *tmp;
	wl_list_for_each_safe(wi, tmp, &output->widgets, link) {
		wl_list_remove(&wi->link);
		widget_instance_destroy(wi);
		free(wi);
	}
	output->widgets_created = false;
}

static void destroy_output(struct output *output) {
	destroy_output_widgets(output);
	layer_surface_destroy(&output->bg);
	if (output->bg_image) {
		cairo_surface_destroy(output->bg_image);
	}
	free(output->bg_image_path);
	if (output->wl_output) {
		wl_output_destroy(output->wl_output);
	}
	free(output->name);
	free(output->identifier);
	wl_list_remove(&output->link);
	free(output);
}

static void sweep_outputs(struct musebg_state *state) {
	struct output *output, *tmp;
	wl_list_for_each_safe(output, tmp, &state->outputs, link) {
		if (output->closed) {
			destroy_output(output);
		}
	}
}

static bool output_matches(const char *pattern, const char *name,
		const char *identifier) {
	if (!pattern || strcmp(pattern, "*") == 0) {
		return true;
	}
	if (name && strcmp(pattern, name) == 0) {
		return true;
	}
	if (identifier && strcmp(pattern, identifier) == 0) {
		return true;
	}
	return false;
}

static bool config_needs_audio(struct musebg_config *cfg, bool preview) {
	struct widget_config *wc;
	wl_list_for_each(wc, &cfg->widgets, link) {
		if (preview && !output_matches(wc->output, "preview", NULL)) {
			continue;
		}
		const struct musebg_widget_ops *ops = widget_ops_lookup(wc->type);
		if (ops && ops->needs_audio) {
			return true;
		}
	}
	return false;
}

static void create_output_widgets(struct output *output) {
	struct musebg_state *state = output->state;
	output->widgets_created = true;
	struct widget_config *wc;
	wl_list_for_each(wc, &state->config.widgets, link) {
		if (!output_matches(wc->output, output->name, output->identifier)) {
			continue;
		}
		struct widget_instance *wi = calloc(1, sizeof(*wi));
		if (!wi) {
			continue;
		}
		if (!widget_instance_prepare(wi, wc, &state->host, output->name,
					(int)output->width, (int)output->height, output->scale)) {
			widget_instance_destroy(wi);
			free(wi);
			continue;
		}
		if (!widget_instance_realize(wi, state->compositor,
					state->layer_shell, output->wl_output)) {
			widget_instance_destroy(wi);
			free(wi);
			continue;
		}
		wl_list_insert(output->widgets.prev, &wi->link);
	}
}

static bool render_background(struct musebg_state *state, struct output *output) {
	if (!output->bg.configured || output->width == 0 || output->height == 0) {
		return false;
	}
	int scale = output->scale > 0 ? output->scale : 1;
	int pixel_w = (int)output->width * scale;
	int pixel_h = (int)output->height * scale;
	if (!buffer_pool_prepare(&output->bg.pool, pixel_w, pixel_h, false)) {
		return false;
	}
	struct shm_buffer *buf = buffer_pool_acquire(&output->bg.pool, state->shm);
	if (!buf) {
		return false;
	}

	struct wallpaper_config *wp = output->wallpaper;
	if (wp && wp->image_path && *wp->image_path) {
		if (!output->bg_image_path ||
				strcmp(output->bg_image_path, wp->image_path) != 0) {
			if (output->bg_image) {
				cairo_surface_destroy(output->bg_image);
			}
			output->bg_image = NULL;
			free(output->bg_image_path);
			output->bg_image_path = strdup(wp->image_path);
			char *full = expand_path(wp->image_path);
			if (full) {
				output->bg_image = musebg_load_image(full);
				free(full);
			}
		}
	} else if (output->bg_image) {
		cairo_surface_destroy(output->bg_image);
		output->bg_image = NULL;
		free(output->bg_image_path);
		output->bg_image_path = NULL;
	}

	cairo_t *cr = buf->cairo;
	cairo_scale(cr, scale, scale);
	paint_wallpaper(cr, wp, output->bg_image, (int)output->width,
			(int)output->height);

	layer_surface_ack(&output->bg);
	shm_buffer_commit(buf, output->bg.surface);
	return true;
}

static void bg_configure(void *data, uint32_t width, uint32_t height, uint32_t serial) {
	(void)serial;
	struct output *output = data;
	if (width != output->width || height != output->height) {
		if (output->widgets_created) {
			destroy_output_widgets(output);
		}
	}
	output->width = width;
	output->height = height;
	output->bg_configured = true;
	output->bg_dirty = true;
	output->bg_retry_at_ms = 0;
}

static void bg_closed(void *data) {
	struct output *output = data;
	output->closed = true;
}

static const struct layer_surface_callbacks bg_callbacks = {
	.configure = bg_configure,
	.closed = bg_closed,
};

static void output_geometry(void *data, struct wl_output *wl_output, int32_t x,
		int32_t y, int32_t width_mm, int32_t height_mm, int32_t subpixel,
		const char *make, const char *model, int32_t transform) {
	(void)data;
	(void)wl_output;
	(void)x;
	(void)y;
	(void)width_mm;
	(void)height_mm;
	(void)subpixel;
	(void)make;
	(void)model;
	(void)transform;
}

static void output_mode(void *data, struct wl_output *wl_output, uint32_t flags,
		int32_t width, int32_t height, int32_t refresh) {
	(void)data;
	(void)wl_output;
	(void)flags;
	(void)width;
	(void)height;
	(void)refresh;
}

static void output_done(void *data, struct wl_output *wl_output) {
	(void)wl_output;
	struct output *output = data;
	struct musebg_state *state = output->state;
	if (output->bg.surface) {
		return;
	}
	output->wallpaper = config_find_wallpaper(&state->config, output->name,
			output->identifier);
	if (!layer_surface_create(&output->bg, state->compositor,
			state->layer_shell, output->wl_output,
			ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, "musebg-background",
			0, 0,
			ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
			ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT |
			ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
			ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT,
			0, 0, 0, 0, output, &bg_callbacks)) {
		musebg_log(MUSEBG_LOG_ERROR, "failed to create background layer surface for output %s",
				output->name ? output->name : "?");
		output->closed = true;
		return;
	}
	if (output->scale > 0 && wl_surface_get_version(output->bg.surface) >=
			WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION) {
		wl_surface_set_buffer_scale(output->bg.surface, output->scale);
	}
}

static void output_scale(void *data, struct wl_output *wl_output, int32_t scale) {
	(void)wl_output;
	struct output *output = data;
	if (scale < 1) {
		scale = 1;
	}
	if (scale == output->scale) {
		return;
	}
	output->scale = scale;
	if (output->bg.surface) {
		if (wl_surface_get_version(output->bg.surface) >=
				WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION) {
			wl_surface_set_buffer_scale(output->bg.surface, scale);
		}
		if (output->bg_configured) {
			output->bg_dirty = true;
			output->bg_retry_at_ms = 0;
		}
	}
	if (output->widgets_created) {
		destroy_output_widgets(output);
	}
}

static void output_name(void *data, struct wl_output *wl_output, const char *name) {
	(void)wl_output;
	struct output *output = data;
	char *copy = name ? strdup(name) : NULL;
	if (!copy) {
		return;
	}
	free(output->name);
	output->name = copy;
}

static void output_description(void *data, struct wl_output *wl_output,
		const char *description) {
	(void)wl_output;
	struct output *output = data;
	if (!description) {
		return;
	}
	const char *paren = strrchr(description, '(');
	if (!paren) {
		return;
	}
	size_t len = (size_t)(paren - description);
	while (len > 0 && isspace((unsigned char)description[len - 1])) {
		len--;
	}
	char *identifier = malloc(len + 1);
	if (!identifier) {
		return;
	}
	memcpy(identifier, description, len);
	identifier[len] = '\0';
	free(output->identifier);
	output->identifier = identifier;
}

static const struct wl_output_listener output_listener = {
	.geometry = output_geometry,
	.mode = output_mode,
	.done = output_done,
	.scale = output_scale,
	.name = output_name,
	.description = output_description,
};

static void handle_global(void *data, struct wl_registry *registry,
		uint32_t name, const char *interface, uint32_t version) {
	struct musebg_state *state = data;
	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		uint32_t bind_version = version < 4 ? version : 4;
		state->compositor = wl_registry_bind(registry, name,
				&wl_compositor_interface, bind_version);
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		state->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	} else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
		state->layer_shell = wl_registry_bind(registry, name,
				&zwlr_layer_shell_v1_interface, 1);
	} else if (strcmp(interface, wl_output_interface.name) == 0) {
		struct output *output = calloc(1, sizeof(*output));
		if (!output) {
			return;
		}
		output->state = state;
		output->wl_name = name;
		output->scale = 1;
		wl_list_init(&output->widgets);
		uint32_t bind_version = version < 4 ? version : 4;
		output->wl_output = wl_registry_bind(registry, name,
				&wl_output_interface, bind_version);
		wl_output_add_listener(output->wl_output, &output_listener, output);
		wl_list_insert(state->outputs.prev, &output->link);
	}
}

static void handle_global_remove(void *data, struct wl_registry *registry,
		uint32_t name) {
	(void)registry;
	struct musebg_state *state = data;
	struct output *output;
	wl_list_for_each(output, &state->outputs, link) {
		if (output->wl_name == name) {
			output->closed = true;
			break;
		}
	}
}

static const struct wl_registry_listener registry_listener = {
	.global = handle_global,
	.global_remove = handle_global_remove,
};

static int compute_timeout(struct musebg_state *state, int64_t now) {
	int timeout = -1;
	struct output *output;
	wl_list_for_each(output, &state->outputs, link) {
		if (output->closed) {
			return 0;
		}
		if (output->bg_configured && !output->widgets_created &&
				output->width > 0 && output->height > 0) {
			return 0;
		}
		if (output->bg_configured && output->bg_dirty) {
			int64_t rem = output->bg_retry_at_ms - now;
			if (rem <= 0) {
				return 0;
			}
			if (timeout < 0 || (int)rem < timeout) {
				timeout = (int)rem;
			}
		}
		struct widget_instance *wi;
		wl_list_for_each(wi, &output->widgets, link) {
			if (wi->closed) {
				return 0;
			}
			if (!wi->surface.configured) {
				continue;
			}
			if (wi->suppressed && !wi->surface.needs_ack) {
				continue;
			}
			if (wi->surface.frame_cb) {
				continue;
			}
			int64_t rem = wi->deadline_ms - now;
			if (rem <= 0) {
				return 0;
			}
			if (rem > 3600000) {
				continue;
			}
			if (timeout < 0 || (int)rem < timeout) {
				timeout = (int)rem;
			}
		}
	}
	int sway_timeout = sway_monitor_timeout_ms(state->sway, now);
	if (sway_timeout >= 0 && (timeout < 0 || sway_timeout < timeout)) {
		timeout = sway_timeout;
	}
	return timeout;
}

static void update_debug_stats(struct musebg_state *state, int64_t now) {
	struct musebg_debug_stats *dbg = &state->host.debug;
	dbg->mono_ms = now;
	dbg->loop_count++;
	dbg->outputs = 0;
	dbg->widgets = 0;
	dbg->pending = 0;
	dbg->repainting = false;
	dbg->sway_connected = sway_monitor_connected(state->sway);
	dbg->sway_tiled = sway_monitor_has_tiled(state->sway);
	dbg->audio = state->audio != NULL;

	struct output *output;
	wl_list_for_each(output, &state->outputs, link) {
		if (output->closed) {
			continue;
		}
		dbg->outputs++;
		if (output->bg_dirty && output->bg_retry_at_ms <= now) {
			dbg->pending++;
		}
		if (output->bg_configured && !output->widgets_created &&
				output->width > 0 && output->height > 0) {
			dbg->pending++;
		}
		struct widget_instance *wi;
		wl_list_for_each(wi, &output->widgets, link) {
			if (wi->closed) {
				continue;
			}
			dbg->widgets++;
			if (wi->ops && wi->ops->is_debug) {
				continue;
			}
			if ((!wi->suppressed || wi->surface.needs_ack) &&
					wi->surface.configured && !wi->surface.frame_cb &&
					wi->deadline_ms <= now) {
				dbg->pending++;
			}
		}
	}
	dbg->repainting = dbg->pending > 0;
}

static void process_frame(struct musebg_state *state) {
	int64_t now = mono_ms();
	time_t wall = time(NULL);
	bool hide_cava = sway_monitor_has_tiled(state->sway);
	sweep_outputs(state);
	update_debug_stats(state, now);
	struct musebg_debug_stats *dbg = &state->host.debug;

	struct output *output;
	wl_list_for_each(output, &state->outputs, link) {
		if (output->closed) {
			continue;
		}
		if (output->bg_configured && !output->widgets_created &&
				output->width > 0 && output->height > 0) {
			create_output_widgets(output);
		}
		if (output->bg_dirty && output->bg_retry_at_ms <= now) {
			output->bg_dirty = false;
			if (!render_background(state, output)) {
				output->bg_dirty = true;
				output->bg_retry_at_ms = now + 50;
			} else {
				output->bg_retry_at_ms = 0;
				dbg->render_count++;
				dbg->last_render_ms = now;
				dbg->repainting = true;
			}
		}
		struct widget_instance *wi, *wi_tmp;
		wl_list_for_each_safe(wi, wi_tmp, &output->widgets, link) {
			if (wi->closed) {
				wl_list_remove(&wi->link);
				widget_instance_destroy(wi);
				free(wi);
				continue;
			}
			if (!wi->surface.configured) {
				continue;
			}
			if (wi->ops && wi->ops->needs_audio) {
				if (hide_cava) {
					if (wi->suppressed && !wi->surface.needs_ack) {
						continue;
					}
					if (wi->clear_retry_at_ms > now) {
						continue;
					}
					if (!widget_instance_clear(wi, state->shm)) {
						wi->clear_retry_at_ms = now + 50;
						wi->deadline_ms = now + 50;
					} else {
						dbg->render_count++;
						dbg->last_render_ms = now;
						dbg->repainting = true;
						wi->suppressed = true;
						wi->clear_retry_at_ms = 0;
						wi->deadline_ms = INT64_MAX;
					}
					continue;
				}
				if (wi->suppressed) {
					wi->suppressed = false;
					wi->clear_retry_at_ms = 0;
					wi->deadline_ms = 0;
				}
			}
			if (!wi->surface.frame_cb && wi->deadline_ms <= now) {
				if (!widget_instance_render(wi, state->shm, now, wall)) {
					wi->deadline_ms = now + 50;
				} else if (!(wi->ops && wi->ops->is_debug)) {
					dbg->render_count++;
					dbg->last_render_ms = now;
					dbg->repainting = true;
				}
			}
		}
	}
}

static int run_wayland(struct musebg_state *state) {
	state->display = wl_display_connect(NULL);
	if (!state->display) {
		musebg_log(MUSEBG_LOG_ERROR, "unable to connect to the Wayland compositor. "
				"If your compositor is running, check the WAYLAND_DISPLAY "
				"environment variable.");
		return 1;
	}
	struct wl_registry *registry = wl_display_get_registry(state->display);
	if (!registry) {
		musebg_log(MUSEBG_LOG_ERROR, "failed to get Wayland registry");
		wl_display_disconnect(state->display);
		state->display = NULL;
		return 1;
	}
	wl_registry_add_listener(registry, &registry_listener, state);
	if (wl_display_roundtrip(state->display) < 0) {
		musebg_log(MUSEBG_LOG_ERROR, "failed to communicate with the compositor");
		sweep_outputs(state);
		wl_registry_destroy(registry);
		wl_display_disconnect(state->display);
		state->display = NULL;
		return 1;
	}
	if (!state->compositor || !state->shm || !state->layer_shell) {
		musebg_log(MUSEBG_LOG_ERROR, "compositor is missing a required interface "
				"(wl_compositor, wl_shm or zwlr_layer_shell_v1)");
		sweep_outputs(state);
		wl_registry_destroy(registry);
		wl_display_disconnect(state->display);
		state->display = NULL;
		return 1;
	}

	struct wl_display *display = state->display;
	if (config_needs_audio(&state->config, false)) {
		state->sway = sway_monitor_create();
	}
	install_signal_handlers();
	int ret = 0;
	state->run = true;

	while (state->run && !stop_requested) {
		if (wl_display_dispatch_pending(display) < 0) {
			ret = -1;
			break;
		}
		if (wl_display_flush(display) < 0 && errno != EAGAIN) {
			ret = -1;
			break;
		}
		while (wl_display_prepare_read(display) != 0) {
			if (wl_display_dispatch_pending(display) < 0) {
				ret = -1;
				break;
			}
		}
		if (ret == -1) {
			break;
		}

		int64_t loop_now = mono_ms();
		sway_monitor_tick(state->sway, loop_now);
		int timeout = compute_timeout(state, loop_now);
		struct pollfd pfds[2] = {
			{
				.fd = wl_display_get_fd(display),
				.events = POLLIN,
			},
		};
		int nfds = 1;
		int sway_fd = sway_monitor_fd(state->sway);
		if (sway_fd >= 0) {
			pfds[1].fd = sway_fd;
			pfds[1].events = POLLIN;
			nfds = 2;
		}
		if (stop_requested) {
			wl_display_cancel_read(display);
			break;
		}
		int pr = poll(pfds, (nfds_t)nfds, timeout);
		if (pr < 0 && errno != EINTR) {
			wl_display_cancel_read(display);
			ret = -1;
			break;
		}
		if (pr > 0 && (pfds[0].revents & POLLIN)) {
			if (wl_display_read_events(display) < 0) {
				ret = -1;
				break;
			}
		} else {
			wl_display_cancel_read(display);
		}
		if (pr > 0 && nfds > 1 &&
				(pfds[1].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) {
			sway_monitor_dispatch(state->sway, mono_ms());
		}
		if (wl_display_dispatch_pending(display) < 0) {
			ret = -1;
			break;
		}
		if (pr > 0 && (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL))) {
			ret = -1;
			break;
		}
		process_frame(state);
	}

	sway_monitor_destroy(state->sway);
	state->sway = NULL;
	sweep_outputs(state);
	wl_registry_destroy(registry);
	wl_display_disconnect(display);
	state->display = NULL;
	return ret < 0 ? 1 : 0;
}

static int run_preview(struct musebg_state *state, const struct cli_options *opts) {
	int width = opts->preview_width;
	int height = opts->preview_height;
	if (width <= 0 || height <= 0) {
		musebg_log(MUSEBG_LOG_ERROR, "invalid preview size %dx%d", width, height);
		return 1;
	}

	struct wallpaper_config *wp = config_find_wallpaper(&state->config,
			"preview", NULL);
	cairo_surface_t *image = NULL;
	if (wp && wp->image_path && *wp->image_path) {
		char *full = expand_path(wp->image_path);
		if (full) {
			image = musebg_load_image(full);
			free(full);
		}
	}

	cairo_surface_t *canvas = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
			width, height);
	if (cairo_surface_status(canvas) != CAIRO_STATUS_SUCCESS) {
		musebg_log(MUSEBG_LOG_ERROR, "failed to allocate preview surface");
		if (image) {
			cairo_surface_destroy(image);
		}
		cairo_surface_destroy(canvas);
		return 1;
	}
	cairo_t *cr = cairo_create(canvas);
	paint_wallpaper(cr, wp, image, width, height);
	cairo_destroy(cr);
	if (image) {
		cairo_surface_destroy(image);
	}

	struct widget_config *wc;
	wl_list_for_each(wc, &state->config.widgets, link) {
		if (!output_matches(wc->output, "preview", NULL)) {
			continue;
		}
		struct widget_instance wi;
		if (!widget_instance_prepare(&wi, wc, &state->host, "preview",
					width, height, 1)) {
			widget_instance_destroy(&wi);
			continue;
		}
		cairo_surface_t *scratch = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
				wi.width, wi.height);
		if (cairo_surface_status(scratch) != CAIRO_STATUS_SUCCESS) {
			cairo_surface_destroy(scratch);
			widget_instance_destroy(&wi);
			continue;
		}
		cairo_t *scr = cairo_create(scratch);
		struct musebg_render_ctx ctx = {
			.mono_ms = mono_ms(),
			.wall_time = time(NULL),
			.scale = 1.0,
			.output_name = "preview",
		};
		int warmup = (wi.ops && wi.ops->type && strcmp(wi.ops->type, "cava") == 0)
			? 45 : 1;
		for (int i = 0; i < warmup; i++) {
			cairo_save(scr);
			cairo_set_operator(scr, CAIRO_OPERATOR_SOURCE);
			cairo_set_source_rgba(scr, 0, 0, 0, 0);
			cairo_paint(scr);
			cairo_set_operator(scr, CAIRO_OPERATOR_OVER);
			widget_instance_draw(&wi, scr, wi.width, wi.height, &ctx);
			cairo_restore(scr);
		}
		cairo_destroy(scr);

		cairo_t *ccr = cairo_create(canvas);
		cairo_set_source_surface(ccr, scratch, wi.x, wi.y);
		cairo_paint(ccr);
		cairo_destroy(ccr);
		cairo_surface_destroy(scratch);
		widget_instance_destroy(&wi);
	}

	cairo_status_t status = cairo_surface_write_to_png(canvas, opts->preview_path);
	cairo_surface_destroy(canvas);
	if (status != CAIRO_STATUS_SUCCESS) {
		musebg_log(MUSEBG_LOG_ERROR, "failed to write preview '%s': %s",
				opts->preview_path, cairo_status_to_string(status));
		return 1;
	}
	musebg_log(MUSEBG_LOG_INFO, "wrote preview to %s (%dx%d)",
			opts->preview_path, width, height);
	return 0;
}

static char *default_config_path(void) {
	const char *xdg = getenv("XDG_CONFIG_HOME");
	if (xdg && *xdg) {
		size_t len = strlen(xdg) + strlen("/musebg/config") + 1;
		char *path = malloc(len);
		if (path) {
			snprintf(path, len, "%s/musebg/config", xdg);
		}
		return path;
	}
	const char *home = getenv("HOME");
	if (home && *home) {
		size_t len = strlen(home) + strlen("/.config/musebg/config") + 1;
		char *path = malloc(len);
		if (path) {
			snprintf(path, len, "%s/.config/musebg/config", home);
		}
		return path;
	}
	return NULL;
}

int main(int argc, char **argv) {
	setlocale(LC_ALL, "");
	musebg_log_init(MUSEBG_LOG_INFO);

	struct musebg_state state;
	memset(&state, 0, sizeof(state));
	wl_list_init(&state.outputs);
	config_init(&state.config);

	struct musebg_config cli;
	config_init(&cli);
	struct cli_options opts;
	bool args_ok = config_parse_args(&cli, argc, argv, &opts);
	if (opts.show_help) {
		print_usage(args_ok ? stdout : stderr);
		config_fini(&cli);
		config_fini(&state.config);
		return args_ok ? EXIT_SUCCESS : EXIT_FAILURE;
	}
	if (!args_ok) {
		config_fini(&cli);
		config_fini(&state.config);
		return EXIT_FAILURE;
	}
	if (opts.show_version) {
		printf("musebg %s\n", MUSEBG_VERSION);
		config_fini(&cli);
		config_fini(&state.config);
		return EXIT_SUCCESS;
	}

	char *config_path = NULL;
	bool config_required = opts.config_path != NULL;
	if (opts.config_path) {
		config_path = strdup(opts.config_path);
	} else {
		config_path = default_config_path();
	}
	if (config_path) {
		if (!config_load_file(&state.config, config_path, config_required)) {
			if (config_required) {
				free(config_path);
				config_fini(&cli);
				config_fini(&state.config);
				return EXIT_FAILURE;
			}
		}
		free(config_path);
	}
	config_merge_wallpapers(&state.config, &cli);
	config_fini(&cli);

	if (config_needs_audio(&state.config, opts.preview_path != NULL)) {
		state.audio = audio_create(&state.config.audio);
	}
	state.host.audio = state.audio;
	state.host.audio_config = &state.config.audio;
	state.host.debug.audio = state.audio != NULL;

	int exit_code = 0;
	if (opts.preview_path) {
		exit_code = run_preview(&state, &opts);
	} else {
		exit_code = run_wayland(&state);
	}

	sweep_outputs(&state);
	audio_destroy(state.audio);
	config_fini(&state.config);
	return exit_code;
}
