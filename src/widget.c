#include "widget.h"
#include "log.h"
#include "render.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const struct musebg_widget_ops *builtin_ops[] = {
	&cava_widget_ops,
	&clock_widget_ops,
	&date_widget_ops,
	&calendar_widget_ops,
	&image_widget_ops,
	&debug_widget_ops,
};

const struct musebg_widget_ops *widget_ops_lookup(const char *type) {
	if (!type) {
		return NULL;
	}
	for (size_t i = 0; i < sizeof(builtin_ops) / sizeof(builtin_ops[0]); i++) {
		if (builtin_ops[i]->type && strcmp(builtin_ops[i]->type, type) == 0) {
			return builtin_ops[i];
		}
	}
	return NULL;
}

bool widget_instance_prepare(struct widget_instance *wi, struct widget_config *cfg,
		struct musebg_host *host, const char *output_name, int out_width,
		int out_height, int scale) {
	memset(wi, 0, sizeof(*wi));
	wl_list_init(&wi->link);
	wi->cfg = cfg;
	wi->host = host;
	wi->scale = scale > 0 ? scale : 1;
	wi->output_name = strdup(output_name ? output_name : "");
	wi->deadline_ms = 0;

	if (!config_resolve_rect(cfg, out_width, out_height, &wi->x, &wi->y,
				&wi->width, &wi->height)) {
		return false;
	}

	const char *bg_spec = config_prop(cfg, "bg", NULL);
	if (bg_spec) {
		uint32_t rgba;
		if (musebg_parse_color(bg_spec, &rgba)) {
			wi->has_bg = true;
			wi->bg_rgba = rgba;
		} else {
			musebg_log(MUSEBG_LOG_ERROR, "widget '%s': invalid bg color '%s'",
					cfg->name, bg_spec);
		}
	}

	wi->radius = config_prop_double(cfg, "radius", 0.0);
	if (wi->radius < 0.0) {
		wi->radius = 0.0;
	}
	double max_r = (wi->width < wi->height ? wi->width : wi->height) / 2.0;
	if (wi->radius > max_r) {
		wi->radius = max_r;
	}

	wi->padding = config_prop_double(cfg, "padding", 0.0);
	if (wi->padding < 0.0) {
		wi->padding = 0.0;
	}
	double max_pad = ((wi->width < wi->height ? wi->width : wi->height) - 1) / 2.0;
	if (max_pad < 0.0) {
		max_pad = 0.0;
	}
	if (wi->padding > max_pad) {
		wi->padding = max_pad;
	}

	wi->ops = widget_ops_lookup(cfg->type);
	if (!wi->ops) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': unknown type '%s'",
				cfg->name, cfg->type ? cfg->type : "");
		return false;
	}
	if (!wi->ops->create) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': type '%s' cannot be created",
				cfg->name, cfg->type);
		return false;
	}
	wi->state = wi->ops->create(cfg, host);
	if (!wi->state) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': failed to create type '%s'",
				cfg->name, cfg->type);
		return false;
	}
	return true;
}

static void widget_configure(void *data, uint32_t width, uint32_t height, uint32_t serial) {
	(void)width;
	(void)height;
	(void)serial;
	struct widget_instance *wi = data;
	wi->configured = true;
	wi->clear_retry_at_ms = 0;
	wi->deadline_ms = 0;
}

static void widget_closed(void *data) {
	struct widget_instance *wi = data;
	wi->closed = true;
}

static const struct layer_surface_callbacks widget_callbacks = {
	.configure = widget_configure,
	.closed = widget_closed,
};

bool widget_instance_realize(struct widget_instance *wi,
		struct wl_compositor *compositor,
		struct zwlr_layer_shell_v1 *layer_shell, struct wl_output *wl_output) {
	if (!layer_surface_create(&wi->surface, compositor, layer_shell, wl_output,
			ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM, "musebg-widget",
			(uint32_t)wi->width, (uint32_t)wi->height,
			ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT,
			wi->y, 0, 0, wi->x, wi, &widget_callbacks)) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': failed to create layer surface",
				wi->cfg ? wi->cfg->name : "?");
		return false;
	}
	if (wl_surface_get_version(wi->surface.surface) >=
			WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION) {
		wl_surface_set_buffer_scale(wi->surface.surface, wi->scale);
	}
	return true;
}

void widget_instance_draw(struct widget_instance *wi, cairo_t *cr, int width,
		int height, const struct musebg_render_ctx *ctx) {
	if (width <= 0 || height <= 0) {
		return;
	}
	cairo_save(cr);

	if (wi->has_bg) {
		musebg_rounded_rect(cr, 0, 0, width, height, wi->radius);
		cairo_set_source_u32(cr, wi->bg_rgba);
		cairo_fill(cr);
	}
	if (wi->radius > 0.0) {
		musebg_rounded_rect(cr, 0, 0, width, height, wi->radius);
	} else {
		cairo_rectangle(cr, 0, 0, width, height);
	}
	cairo_clip(cr);

	if (wi->padding > 0.0) {
		cairo_translate(cr, wi->padding, wi->padding);
	}
	int content_w = width - (int)ceil(wi->padding * 2.0);
	int content_h = height - (int)ceil(wi->padding * 2.0);
	if (content_w < 1) {
		content_w = 1;
	}
	if (content_h < 1) {
		content_h = 1;
	}

	if (wi->ops && wi->ops->render && wi->state) {
		wi->ops->render(wi->state, cr, content_w, content_h, ctx);
	}
	cairo_restore(cr);
}

bool widget_instance_clear(struct widget_instance *wi, struct wl_shm *shm) {
	if (!wi->surface.configured || !wi->surface.surface) {
		return false;
	}
	int width = wi->width;
	int height = wi->height;
	if (wi->surface.width > 0 && wi->surface.height > 0) {
		width = (int)wi->surface.width;
		height = (int)wi->surface.height;
	}
	int pixel_w = width * wi->scale;
	int pixel_h = height * wi->scale;
	if (!buffer_pool_prepare(&wi->surface.pool, pixel_w, pixel_h, true)) {
		return false;
	}
	struct shm_buffer *buf = buffer_pool_acquire(&wi->surface.pool, shm);
	if (!buf) {
		return false;
	}
	layer_surface_ack(&wi->surface);
	shm_buffer_commit(buf, wi->surface.surface);
	return true;
}

bool widget_instance_render(struct widget_instance *wi, struct wl_shm *shm,
		int64_t mono_ms, time_t wall_time) {
	if (!wi->surface.configured || !wi->surface.surface) {
		return false;
	}
	int width = wi->width;
	int height = wi->height;
	if (wi->surface.width > 0 && wi->surface.height > 0) {
		width = (int)wi->surface.width;
		height = (int)wi->surface.height;
	}
	int pixel_w = width * wi->scale;
	int pixel_h = height * wi->scale;
	if (!buffer_pool_prepare(&wi->surface.pool, pixel_w, pixel_h, true)) {
		return false;
	}
	struct shm_buffer *buf = buffer_pool_acquire(&wi->surface.pool, shm);
	if (!buf) {
		return false;
	}

	cairo_t *cr = buf->cairo;
	cairo_scale(cr, wi->scale, wi->scale);
	struct musebg_render_ctx ctx = {
		.mono_ms = mono_ms,
		.wall_time = wall_time,
		.scale = wi->scale,
		.output_name = wi->output_name,
	};
	widget_instance_draw(wi, cr, width, height, &ctx);

	layer_surface_ack(&wi->surface);
	layer_surface_request_frame(&wi->surface);
	shm_buffer_commit(buf, wi->surface.surface);

	int64_t timeout = -1;
	if (wi->ops && wi->ops->next_timeout_ms && wi->state) {
		timeout = wi->ops->next_timeout_ms(wi->state, mono_ms);
	}
	if (timeout < 0) {
		wi->deadline_ms = INT64_MAX;
	} else {
		if (timeout < 1) {
			timeout = 1;
		}
		wi->deadline_ms = mono_ms + timeout;
	}
	return true;
}

void widget_instance_destroy(struct widget_instance *wi) {
	if (!wi) {
		return;
	}
	layer_surface_destroy(&wi->surface);
	if (wi->ops && wi->ops->destroy && wi->state) {
		wi->ops->destroy(wi->state);
	}
	wi->state = NULL;
	free(wi->output_name);
	wi->output_name = NULL;
}
