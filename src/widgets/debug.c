#include "log.h"
#include "render.h"
#include "widget.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef MUSEBG_VERSION
#define MUSEBG_VERSION "0.1.0"
#endif

struct debug_state {
	char *font;
	double font_size;
	uint32_t color;
	enum text_align align;
	enum text_valign valign;
	int interval_ms;

	const struct musebg_debug_stats *stats;
	const struct audio_config *audio_config;

	bool have_sample;
	uint64_t last_renders;
	int64_t last_sample_ms;
	double fps;
};

static void *debug_create(const struct widget_config *cfg, struct musebg_host *host) {
	struct debug_state *st = calloc(1, sizeof(*st));
	if (!st) {
		return NULL;
	}
	const char *font = config_prop(cfg, "font", "monospace");
	st->font = strdup(font && *font ? font : "monospace");
	if (!st->font) {
		free(st);
		return NULL;
	}
	st->font_size = config_prop_double(cfg, "font_size", 0.0);
	if (st->font_size < 0.0) {
		st->font_size = 0.0;
	}
	const char *color = config_prop(cfg, "color", "#ffffff");
	if (!musebg_parse_color(color, &st->color)) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': invalid color '%s'",
				cfg->name, color);
		st->color = 0xFFFFFFFF;
	}
	const char *align = config_prop(cfg, "align", "left");
	if (strcmp(align, "center") == 0) {
		st->align = TEXT_ALIGN_CENTER;
	} else if (strcmp(align, "right") == 0) {
		st->align = TEXT_ALIGN_RIGHT;
	} else {
		st->align = TEXT_ALIGN_LEFT;
	}
	const char *valign = config_prop(cfg, "valign", "top");
	if (strcmp(valign, "middle") == 0) {
		st->valign = TEXT_VALIGN_MIDDLE;
	} else if (strcmp(valign, "bottom") == 0) {
		st->valign = TEXT_VALIGN_BOTTOM;
	} else {
		st->valign = TEXT_VALIGN_TOP;
	}
	st->interval_ms = config_prop_int(cfg, "interval", 500);
	if (st->interval_ms < 50) {
		st->interval_ms = 50;
	} else if (st->interval_ms > 60000) {
		st->interval_ms = 60000;
	}
	if (host) {
		st->stats = &host->debug;
		st->audio_config = host->audio_config;
	}
	return st;
}

static void debug_destroy(void *state) {
	struct debug_state *st = state;
	if (!st) {
		return;
	}
	free(st->font);
	free(st);
}

static void appendf(char *buf, size_t cap, size_t *off, const char *fmt, ...) {
	if (*off >= cap) {
		return;
	}
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(buf + *off, cap - *off, fmt, ap);
	va_end(ap);
	if (n < 0) {
		return;
	}
	*off += (size_t)n;
	if (*off >= cap) {
		*off = cap - 1;
	}
}

static void debug_update_fps(struct debug_state *st, int64_t now) {
	const struct musebg_debug_stats *s = st->stats;
	if (!s) {
		return;
	}
	if (st->have_sample && now > st->last_sample_ms &&
			s->render_count >= st->last_renders) {
		uint64_t delta = s->render_count - st->last_renders;
		double dt = (double)(now - st->last_sample_ms) / 1000.0;
		if (dt > 0.0) {
			st->fps = (double)delta / dt;
		}
	}
	st->last_sample_ms = now;
	st->last_renders = s->render_count;
	st->have_sample = true;
}

static void debug_format(struct debug_state *st, const struct musebg_render_ctx *ctx,
		char *buf, size_t cap) {
	const struct musebg_debug_stats *s = st->stats;
	size_t off = 0;
	buf[0] = '\0';

	appendf(buf, cap, &off, "musebg %s\n", MUSEBG_VERSION);
	appendf(buf, cap, &off, "output: %s (scale %.0f)\n",
			ctx && ctx->output_name && *ctx->output_name ? ctx->output_name : "?",
			ctx ? ctx->scale : 1.0);
	if (!s) {
		appendf(buf, cap, &off, "state: unavailable\n");
		return;
	}

	if (s->loop_count == 0) {
		appendf(buf, cap, &off, "state: not running\n");
	} else if (s->repainting) {
		appendf(buf, cap, &off, "state: repainting (pending %d)\n", s->pending);
	} else {
		appendf(buf, cap, &off, "state: idle\n");
	}

	appendf(buf, cap, &off, "loop: %llu  renders: %llu\n",
			(unsigned long long)s->loop_count,
			(unsigned long long)s->render_count);

	appendf(buf, cap, &off, "fps: %.1f  ", st->fps);
	if (s->last_render_ms <= 0) {
		appendf(buf, cap, &off, "last render: never\n");
	} else {
		int64_t age = s->mono_ms >= s->last_render_ms
			? s->mono_ms - s->last_render_ms : 0;
		appendf(buf, cap, &off, "last render: %lldms ago\n", (long long)age);
	}

	appendf(buf, cap, &off, "widgets: %d  outputs: %d\n", s->widgets, s->outputs);

	if (s->sway_tiled) {
		appendf(buf, cap, &off, "sway: tiled (cava hidden)\n");
	} else if (s->sway_connected) {
		appendf(buf, cap, &off, "sway: connected\n");
	} else {
		appendf(buf, cap, &off, "sway: off\n");
	}

	if (!s->audio) {
		appendf(buf, cap, &off, "audio: off\n");
	} else {
		const char *src = st->audio_config ? st->audio_config->source : NULL;
		if (!src || !*src) {
			src = "auto";
		}
		int rate = st->audio_config ? st->audio_config->rate : 0;
		appendf(buf, cap, &off, "audio: %.24s @%dHz\n", src, rate);
	}
}

static void debug_render(void *state, cairo_t *cr, int width, int height,
		const struct musebg_render_ctx *ctx) {
	struct debug_state *st = state;
	if (width <= 0 || height <= 0) {
		return;
	}
	int64_t now = ctx ? ctx->mono_ms : 0;
	if (st->stats && st->stats->mono_ms > 0) {
		now = st->stats->mono_ms;
	}
	debug_update_fps(st, now);

	char buf[1024];
	debug_format(st, ctx, buf, sizeof(buf));

	int lines = 1;
	for (const char *p = buf; *p; p++) {
		if (*p == '\n' && p[1] != '\0') {
			lines++;
		}
	}
	double font_size = st->font_size > 0.0
		? st->font_size : ((double)height / lines) * 0.78;
	if (font_size < 4.0) {
		font_size = 4.0;
	}
	PangoLayout *layout = musebg_text_layout(cr, st->font, font_size);
	double w = 0, h = 0;
	musebg_text_measure(layout, buf, &w, &h);
	if (w > 0 && h > 0 && (w > width || h > height)) {
		double factor = 1.0;
		if (w > (double)width) {
			factor = (double)width / w;
		}
		if (h > (double)height) {
			double fy = (double)height / h;
			if (fy < factor) {
				factor = fy;
			}
		}
		if (factor < 1.0) {
			g_object_unref(layout);
			font_size *= factor;
			if (font_size < 1.0) {
				font_size = 1.0;
			}
			layout = musebg_text_layout(cr, st->font, font_size);
			musebg_text_measure(layout, buf, &w, &h);
		}
	}

	double x;
	switch (st->align) {
	case TEXT_ALIGN_CENTER:
		x = ((double)width - w) / 2.0;
		break;
	case TEXT_ALIGN_RIGHT:
		x = (double)width - w;
		break;
	case TEXT_ALIGN_LEFT:
	default:
		x = 0.0;
		break;
	}
	double y;
	switch (st->valign) {
	case TEXT_VALIGN_MIDDLE:
		y = ((double)height - h) / 2.0;
		break;
	case TEXT_VALIGN_BOTTOM:
		y = (double)height - h;
		break;
	case TEXT_VALIGN_TOP:
	default:
		y = 0.0;
		break;
	}
	musebg_text_draw(cr, layout, x, y, st->color);
	g_object_unref(layout);
}

static int64_t debug_next_timeout(void *state, int64_t mono_ms) {
	(void)mono_ms;
	struct debug_state *st = state;
	return st->interval_ms;
}

const struct musebg_widget_ops debug_widget_ops = {
	.type = "debug",
	.is_debug = true,
	.create = debug_create,
	.destroy = debug_destroy,
	.render = debug_render,
	.next_timeout_ms = debug_next_timeout,
};
