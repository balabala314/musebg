#include "log.h"
#include "render.h"
#include "widget.h"

#include <langinfo.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct calendar_state {
	char *font;
	double font_size;
	uint32_t color;
	uint32_t accent;
	uint32_t accent_text;
	int week_start; /* 0 = Sunday, 1 = Monday */
};

static int days_in_month(int year, int month) {
	static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	if (month == 1) {
		int leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
		return leap ? 29 : 28;
	}
	return days[month];
}

static uint32_t contrast_color(uint32_t rgba) {
	double r = ((rgba >> 24) & 0xFF) / 255.0;
	double g = ((rgba >> 16) & 0xFF) / 255.0;
	double b = ((rgba >> 8) & 0xFF) / 255.0;
	double luminance = 0.299 * r + 0.587 * g + 0.114 * b;
	return luminance > 0.6 ? 0x000000FF : 0xFFFFFFFF;
}

static uint32_t dim_color(uint32_t rgba, double factor) {
	uint32_t alpha = rgba & 0xFF;
	uint32_t dimmed = (uint32_t)lround(alpha * factor);
	return (rgba & 0xFFFFFF00u) | dimmed;
}

static void *calendar_create(const struct widget_config *cfg, struct musebg_host *host) {
	(void)host;
	struct calendar_state *st = calloc(1, sizeof(*st));
	if (!st) {
		return NULL;
	}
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
	const char *accent = config_prop(cfg, "accent", NULL);
	if (!accent) {
		st->accent = st->color;
	} else if (!musebg_parse_color(accent, &st->accent)) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': invalid accent '%s'",
				cfg->name, accent);
		st->accent = st->color;
	}
	const char *accent_text = config_prop(cfg, "accent_text", NULL);
	if (!accent_text) {
		st->accent_text = contrast_color(st->accent);
	} else if (!musebg_parse_color(accent_text, &st->accent_text)) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': invalid accent_text '%s'",
				cfg->name, accent_text);
		st->accent_text = contrast_color(st->accent);
	}
	const char *week_start = config_prop(cfg, "week_start", "monday");
	if (strcmp(week_start, "sunday") == 0 || strcmp(week_start, "sun") == 0 ||
			strcmp(week_start, "0") == 0) {
		st->week_start = 0;
	} else {
		st->week_start = 1;
	}
	return st;
}

static void calendar_destroy(void *state) {
	struct calendar_state *st = state;
	if (!st) {
		return;
	}
	free(st->font);
	free(st);
}

static void calendar_render(void *state, cairo_t *cr, int width, int height,
		const struct musebg_render_ctx *ctx) {
	struct calendar_state *st = state;
	if (width <= 0 || height <= 0) {
		return;
	}

	struct tm tm;
	localtime_r(&ctx->wall_time, &tm);
	int year = tm.tm_year + 1900;
	int month = tm.tm_mon;
	int today = tm.tm_mday;

	struct tm first = tm;
	first.tm_mday = 1;
	first.tm_hour = 12;
	first.tm_min = 0;
	first.tm_sec = 0;
	first.tm_isdst = -1;
	if (mktime(&first) == (time_t)-1) {
		return;
	}
	int first_wday = first.tm_wday; /* 0 = Sunday */
	int days = days_in_month(year, month);
	int offset = (first_wday - st->week_start + 7) % 7;
	int weeks = (offset + days + 6) / 7;
	int rows = 2 + weeks;

	double row_h = (double)height / rows;
	double col_w = (double)width / 7.0;
	double font_size = st->font_size > 0.0 ? st->font_size : row_h * 0.52;
	if (font_size < 5.0) {
		font_size = 5.0;
	}

	char header[64];
	if (strftime(header, sizeof(header), "%B %Y", &tm) == 0) {
		snprintf(header, sizeof(header), "%04d-%02d", year, month + 1);
	}

	/* Month and year. */
	PangoLayout *layout = musebg_text_layout_fit(cr, header, st->font,
			font_size * 1.05, width);
	double w = 0, h = 0;
	musebg_text_measure(layout, header, &w, &h);
	musebg_text_draw(cr, layout, (width - w) / 2.0, (row_h - h) / 2.0, st->color);
	g_object_unref(layout);

	/* Weekday abbreviations, uniformly shrunk if any label exceeds a column. */
	double weekday_size = font_size * 0.85;
	PangoLayout *weekday_layout = musebg_text_layout(cr, st->font, weekday_size);
	double max_wday_w = 0.0;
	for (int col = 0; col < 7; col++) {
		int wday = (st->week_start + col) % 7;
		const char *label = nl_langinfo(ABDAY_1 + wday);
		if (!label) {
			label = "";
		}
		musebg_text_measure(weekday_layout, label, &w, &h);
		if (w > max_wday_w) {
			max_wday_w = w;
		}
	}
	double max_col_w = col_w * 0.95;
	if (max_col_w > 0.0 && max_wday_w > max_col_w) {
		g_object_unref(weekday_layout);
		weekday_size *= max_col_w / max_wday_w;
		if (weekday_size < 1.0) {
			weekday_size = 1.0;
		}
		weekday_layout = musebg_text_layout(cr, st->font, weekday_size);
	}
	uint32_t weekday_color = dim_color(st->color, 0.65);
	for (int col = 0; col < 7; col++) {
		int wday = (st->week_start + col) % 7;
		const char *label = nl_langinfo(ABDAY_1 + wday);
		if (!label) {
			label = "";
		}
		musebg_text_measure(weekday_layout, label, &w, &h);
		double x = col * col_w + (col_w - w) / 2.0;
		double y = row_h + (row_h - h) / 2.0;
		musebg_text_draw(cr, weekday_layout, x, y, weekday_color);
	}
	g_object_unref(weekday_layout);

	/* Day numbers. */
	PangoLayout *cell_layout = musebg_text_layout(cr, st->font, font_size);
	double highlight = (col_w < row_h ? col_w : row_h) * 0.82;
	for (int day = 1; day <= days; day++) {
		int pos = offset + day - 1;
		int col = pos % 7;
		int week = pos / 7;
		double cell_x = col * col_w;
		double cell_y = (2 + week) * row_h;
		char num[16];
		snprintf(num, sizeof(num), "%d", day);
		musebg_text_measure(cell_layout, num, &w, &h);
		double tx = cell_x + (col_w - w) / 2.0;
		double ty = cell_y + (row_h - h) / 2.0;
		if (day == today) {
			double bx = cell_x + (col_w - highlight) / 2.0;
			double by = cell_y + (row_h - highlight) / 2.0;
			musebg_rounded_rect(cr, bx, by, highlight, highlight, highlight * 0.28);
			cairo_set_source_u32(cr, st->accent);
			cairo_fill(cr);
			musebg_text_draw(cr, cell_layout, tx, ty, st->accent_text);
		} else {
			musebg_text_draw(cr, cell_layout, tx, ty, st->color);
		}
	}
	g_object_unref(cell_layout);
}

static int64_t calendar_next_timeout(void *state, int64_t mono_ms) {
	(void)state;
	(void)mono_ms;
	return musebg_ms_until_next_midnight();
}

const struct musebg_widget_ops calendar_widget_ops = {
	.type = "calendar",
	.create = calendar_create,
	.destroy = calendar_destroy,
	.render = calendar_render,
	.next_timeout_ms = calendar_next_timeout,
};
