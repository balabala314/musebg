#include "log.h"
#include "render.h"
#include "widget.h"

#include <stdlib.h>
#include <string.h>

struct image_state {
	cairo_surface_t *image;
	enum bg_mode mode;
	double opacity;
};

static void *image_create(const struct widget_config *cfg, struct musebg_host *host) {
	(void)host;
	const char *path = config_prop(cfg, "image", NULL);
	if (!path || !*path) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': missing required 'image'",
				cfg->name);
		return NULL;
	}
	char *full = expand_path(path);
	if (!full) {
		return NULL;
	}
	cairo_surface_t *image = musebg_load_image(full);
	free(full);
	if (!image) {
		return NULL;
	}

	struct image_state *st = calloc(1, sizeof(*st));
	if (!st) {
		cairo_surface_destroy(image);
		return NULL;
	}
	st->image = image;
	const char *mode = config_prop(cfg, "mode", "fit");
	st->mode = musebg_parse_bg_mode(mode);
	if (st->mode == BG_MODE_INVALID) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': invalid mode '%s' "
				"(expected stretch, fill, fit, center or tile)",
				cfg->name, mode);
		st->mode = BG_MODE_FIT;
	}
	st->opacity = config_prop_double(cfg, "opacity", 1.0);
	if (st->opacity < 0.0) {
		st->opacity = 0.0;
	} else if (st->opacity > 1.0) {
		st->opacity = 1.0;
	}
	return st;
}

static void image_destroy(void *state) {
	struct image_state *st = state;
	if (!st) {
		return;
	}
	if (st->image) {
		cairo_surface_destroy(st->image);
	}
	free(st);
}

static void image_render(void *state, cairo_t *cr, int width, int height,
		const struct musebg_render_ctx *ctx) {
	(void)ctx;
	struct image_state *st = state;
	musebg_render_image(cr, st->image, st->mode, width, height, st->opacity);
}

static int64_t image_timeout(void *state, int64_t mono_ms) {
	(void)state;
	(void)mono_ms;
	return -1;
}

const struct musebg_widget_ops image_widget_ops = {
	.type = "image",
	.create = image_create,
	.destroy = image_destroy,
	.render = image_render,
	.next_timeout_ms = image_timeout,
};
