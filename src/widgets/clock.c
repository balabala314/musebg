#include "log.h"
#include "render.h"
#include "widget.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

enum time_granularity {
	GRAN_DAY,
	GRAN_MINUTE,
	GRAN_SECOND,
};

struct clock_state {
	char *format;
	char *font;
	double font_size;
	uint32_t color;
	enum text_align align;
	enum text_valign valign;
	enum time_granularity granularity;
};

static enum time_granularity format_granularity(const char *fmt) {
	enum time_granularity granularity = GRAN_DAY;
	for (const char *p = fmt; *p; p++) {
		if (*p != '%') {
			continue;
		}
		p++;
		if (*p == '\0') {
			break;
		}
		while (*p && (strchr("EO-_0^#", *p) || (*p >= '1' && *p <= '9'))) {
			p++;
		}
		if (!*p) {
			break;
		}
		char conv = *p;
		if (conv == 'S' || conv == 'T' || conv == 's' || conv == 'X' ||
				conv == 'c' || conv == 'r') {
			return GRAN_SECOND;
		}
		if (conv == 'M' || conv == 'H' || conv == 'I' || conv == 'k' ||
				conv == 'l' || conv == 'R' || conv == 'p' || conv == 'P') {
			granularity = GRAN_MINUTE;
		}
	}
	return granularity;
}

static void *clock_create_common(const struct widget_config *cfg, const char *default_format) {
	struct clock_state *st = calloc(1, sizeof(*st));
	if (!st) {
		return NULL;
	}
	const char *format = config_prop(cfg, "format", default_format);
	st->format = strdup(format ? format : default_format);
	const char *font = config_prop(cfg, "font", "sans");
	st->font = strdup(font);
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
	const char *align = config_prop(cfg, "align", "center");
	if (strcmp(align, "left") == 0) {
		st->align = TEXT_ALIGN_LEFT;
	} else if (strcmp(align, "right") == 0) {
		st->align = TEXT_ALIGN_RIGHT;
	} else {
		st->align = TEXT_ALIGN_CENTER;
	}
	const char *valign = config_prop(cfg, "valign", "middle");
	if (strcmp(valign, "top") == 0) {
		st->valign = TEXT_VALIGN_TOP;
	} else if (strcmp(valign, "bottom") == 0) {
		st->valign = TEXT_VALIGN_BOTTOM;
	} else {
		st->valign = TEXT_VALIGN_MIDDLE;
	}
	st->granularity = format_granularity(st->format);
	return st;
}

static void clock_destroy_state(void *state) {
	struct clock_state *st = state;
	if (!st) {
		return;
	}
	free(st->format);
	free(st->font);
	free(st);
}

static void clock_render(void *state, cairo_t *cr, int width, int height,
		const struct musebg_render_ctx *ctx) {
	struct clock_state *st = state;
	if (width <= 0 || height <= 0) {
		return;
	}
	struct tm tm;
	localtime_r(&ctx->wall_time, &tm);
	char buf[256];
	if (strftime(buf, sizeof(buf), st->format, &tm) == 0) {
		return;
	}
	double font_size = st->font_size > 0.0 ? st->font_size : height * 0.75;
	PangoLayout *layout = musebg_text_layout(cr, st->font, font_size);
	double w = 0, h = 0;
	musebg_text_measure(layout, buf, &w, &h);
	if (w > 0 && h > 0 && (w > width || h > height)) {
		double factor = 1.0;
		if (w > width) {
			factor = (double)width / w;
		}
		if (h > height) {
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
	case TEXT_ALIGN_LEFT:
		x = 0;
		break;
	case TEXT_ALIGN_RIGHT:
		x = width - w;
		break;
	case TEXT_ALIGN_CENTER:
	default:
		x = (width - w) / 2.0;
		break;
	}
	double y;
	switch (st->valign) {
	case TEXT_VALIGN_TOP:
		y = 0;
		break;
	case TEXT_VALIGN_BOTTOM:
		y = height - h;
		break;
	case TEXT_VALIGN_MIDDLE:
	default:
		y = (height - h) / 2.0;
		break;
	}
	musebg_text_draw(cr, layout, x, y, st->color);
	g_object_unref(layout);
}

static int64_t clock_next_timeout(void *state, int64_t mono_ms) {
	(void)mono_ms;
	struct clock_state *st = state;
	switch (st->granularity) {
	case GRAN_SECOND:
		return musebg_ms_until_next_second();
	case GRAN_MINUTE:
		return musebg_ms_until_next_minute();
	case GRAN_DAY:
	default:
		return musebg_ms_until_next_midnight();
	}
}

static void *clock_create(const struct widget_config *cfg, struct musebg_host *host) {
	(void)host;
	return clock_create_common(cfg, "%H:%M");
}

static void *date_create(const struct widget_config *cfg, struct musebg_host *host) {
	(void)host;
	return clock_create_common(cfg, "%Y-%m-%d");
}

const struct musebg_widget_ops clock_widget_ops = {
	.type = "clock",
	.create = clock_create,
	.destroy = clock_destroy_state,
	.render = clock_render,
	.next_timeout_ms = clock_next_timeout,
};

const struct musebg_widget_ops date_widget_ops = {
	.type = "date",
	.create = date_create,
	.destroy = clock_destroy_state,
	.render = clock_render,
	.next_timeout_ms = clock_next_timeout,
};
