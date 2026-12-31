#include "cavacore.h"
#include "log.h"
#include "render.h"
#include "widget.h"

#include <stdbool.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum cava_orientation {
	CAVA_ORIENT_BOTTOM,
	CAVA_ORIENT_TOP,
	CAVA_ORIENT_CENTER,
};

struct cava_state {
	struct cava_plan *plan;
	struct musebg_audio *audio;
	int bars; /* total bars displayed */
	int channels; /* 1 (mono) or 2 (stereo, mirrored) */
	int channel_bars; /* bars per channel fed to cava */
	int fps;
	int spf; /* frames fed to cava per frame */
	int rate;
	double gap;
	double length_scale;
	bool length_clamp;
	enum cava_orientation orientation;
	uint32_t color1;
	uint32_t color2;
	double *out; /* display values, st->bars entries */
	double *raw; /* cava_execute output, channel_bars * channels */
	double *chunk; /* spf * channels samples */
	uint64_t cursor;
	int64_t last_audio_ms;
	double period_ms;
	double next_due_ms;
	cairo_pattern_t *pattern;
	int pattern_w;
	int pattern_h;
};

static void color_components(uint32_t rgba, double *r, double *g, double *b, double *a) {
	*r = ((rgba >> 24) & 0xFF) / 255.0;
	*g = ((rgba >> 16) & 0xFF) / 255.0;
	*b = ((rgba >> 8) & 0xFF) / 255.0;
	*a = (rgba & 0xFF) / 255.0;
}

static bool parse_bool(const char *value, bool *out) {
	if (!value) {
		return false;
	}
	if (strcmp(value, "1") == 0 || strcmp(value, "true") == 0 ||
			strcmp(value, "yes") == 0 || strcmp(value, "on") == 0) {
		*out = true;
		return true;
	}
	if (strcmp(value, "0") == 0 || strcmp(value, "false") == 0 ||
			strcmp(value, "no") == 0 || strcmp(value, "off") == 0) {
		*out = false;
		return true;
	}
	return false;
}

static void assemble_bars(struct cava_state *st) {
	if (st->channels == 2) {
		const double *left = st->raw;
		const double *right = st->raw + st->channel_bars;
		int half = st->channel_bars;
		/* Mirror cava's default stereo layout: low frequencies at the
		 * center, high frequencies at both outer edges. */
		for (int i = 0; i < half; i++) {
			st->out[i] = left[half - 1 - i];
			st->out[half + i] = right[i];
		}
	} else {
		memcpy(st->out, st->raw, (size_t)st->bars * sizeof(double));
	}
}

static void *cava_create(const struct widget_config *cfg, struct musebg_host *host) {
	struct cava_state *st = calloc(1, sizeof(*st));
	if (!st) {
		return NULL;
	}
	st->audio = host ? host->audio : NULL;
	st->rate = audio_rate(st->audio);

	st->bars = config_prop_int(cfg, "bars", 64);
	if (st->bars < 1) {
		st->bars = 1;
	} else if (st->bars > 512) {
		st->bars = 512;
	}
	bool stereo = true;
	const char *stereo_spec = config_prop(cfg, "stereo", NULL);
	if (stereo_spec && !parse_bool(stereo_spec, &stereo)) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': invalid stereo '%s' "
				"(expected true or false)", cfg->name, stereo_spec);
		stereo = true;
	}
	st->channels = stereo ? 2 : 1;
	if (st->channels == 2) {
		/* Stereo needs an even number of bars: one half per channel. */
		if (st->bars < 2) {
			st->bars = 2;
		} else if (st->bars % 2 != 0) {
			st->bars--;
		}
	}
	st->channel_bars = st->bars / st->channels;
	st->fps = config_prop_int(cfg, "fps", 60);
	if (st->fps < 1) {
		st->fps = 1;
	} else if (st->fps > 240) {
		st->fps = 240;
	}
	st->spf = st->rate / st->fps;
	if (st->spf < 1) {
		st->spf = 1;
	} else if (st->spf > 4096) {
		st->spf = 4096;
	}
	st->gap = config_prop_double(cfg, "gap", 2.0);
	if (st->gap < 0.0) {
		st->gap = 0.0;
	}
	st->length_scale = config_prop_double(cfg, "length_scale", 1.0);
	if (st->length_scale < 0.0) {
		st->length_scale = 0.0;
	}
	st->length_clamp = true;
	const char *clamp_spec = config_prop(cfg, "length_clamp", NULL);
	if (clamp_spec && !parse_bool(clamp_spec, &st->length_clamp)) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': invalid length_clamp '%s' "
				"(expected true or false)", cfg->name, clamp_spec);
		st->length_clamp = true;
	}

	const char *orientation = config_prop(cfg, "orientation", "bottom");
	if (strcmp(orientation, "top") == 0) {
		st->orientation = CAVA_ORIENT_TOP;
	} else if (strcmp(orientation, "center") == 0) {
		st->orientation = CAVA_ORIENT_CENTER;
	} else if (strcmp(orientation, "bottom") == 0) {
		st->orientation = CAVA_ORIENT_BOTTOM;
	} else {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': invalid orientation '%s' "
				"(expected bottom, top or center)", cfg->name, orientation);
		st->orientation = CAVA_ORIENT_BOTTOM;
	}

	uint32_t color1 = 0x00FF9CFF;
	const char *spec = config_prop(cfg, "color", NULL);
	if (spec && !musebg_parse_color(spec, &color1)) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': invalid color '%s'",
				cfg->name, spec);
		color1 = 0x00FF9CFF;
	}
	st->color1 = color1;
	st->color2 = color1;
	spec = config_prop(cfg, "color2", NULL);
	if (spec && !musebg_parse_color(spec, &st->color2)) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': invalid color2 '%s'",
				cfg->name, spec);
		st->color2 = color1;
	}

	const struct audio_config *ac = host ? host->audio_config : NULL;
	int autosens = ac ? ac->autosens : 1;
	double noise = ac ? ac->noise_reduction : 0.77;
	int low = ac ? ac->low_cutoff : 50;
	int high = ac ? ac->high_cutoff : 10000;
	int scaling = ac ? ac->scaling : CAVA_SCALING_LINEAR;

	st->plan = cava_init(st->channel_bars, (unsigned int)st->rate, st->channels,
			autosens, noise, low, high, scaling);
	if (!st->plan) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': cava_init failed",
				cfg->name);
		free(st);
		return NULL;
	}
	if (st->plan->status < 0) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': cava_init failed: %s",
				cfg->name, st->plan->error_message);
		free(st->plan);
		free(st);
		return NULL;
	}
	/* autosens still targets a peak of 1.0, but keep headroom when the
	 * bars are scaled down so loud peaks are not clipped at length_scale. */
	if (st->length_scale > 0.0 && st->length_scale < 1.0) {
		st->plan->autosens_max = 1.0 / st->length_scale;
	}

	st->period_ms = 1000.0 * (double)st->spf / (double)st->rate;
	if (st->period_ms < 1.0) {
		st->period_ms = 1.0;
	}
	st->out = calloc((size_t)st->bars, sizeof(double));
	st->raw = calloc((size_t)st->channel_bars * (size_t)st->channels,
			sizeof(double));
	st->chunk = calloc((size_t)st->spf * (size_t)st->channels, sizeof(double));
	if (!st->out || !st->raw || !st->chunk) {
		cava_destroy(st->plan);
		free(st->plan);
		free(st->out);
		free(st->raw);
		free(st->chunk);
		free(st);
		return NULL;
	}
	return st;
}

static void cava_destroy_state(void *state) {
	struct cava_state *st = state;
	if (!st) {
		return;
	}
	if (st->plan) {
		cava_destroy(st->plan);
		free(st->plan);
	}
	if (st->pattern) {
		cairo_pattern_destroy(st->pattern);
	}
	free(st->out);
	free(st->raw);
	free(st->chunk);
	free(st);
}

static cairo_pattern_t *cava_pattern(struct cava_state *st, int width, int height) {
	if (st->pattern && st->pattern_w == width && st->pattern_h == height) {
		return st->pattern;
	}
	if (st->pattern) {
		cairo_pattern_destroy(st->pattern);
	}
	double c1[4], c2[4];
	color_components(st->color1, &c1[0], &c1[1], &c1[2], &c1[3]);
	color_components(st->color2, &c2[0], &c2[1], &c2[2], &c2[3]);
	cairo_pattern_t *pat = cairo_pattern_create_linear(0, 0, 0, height);
	switch (st->orientation) {
	case CAVA_ORIENT_TOP:
		cairo_pattern_add_color_stop_rgba(pat, 0.0, c1[0], c1[1], c1[2], c1[3]);
		cairo_pattern_add_color_stop_rgba(pat, 1.0, c2[0], c2[1], c2[2], c2[3]);
		break;
	case CAVA_ORIENT_CENTER:
		cairo_pattern_add_color_stop_rgba(pat, 0.0, c2[0], c2[1], c2[2], c2[3]);
		cairo_pattern_add_color_stop_rgba(pat, 0.5, c1[0], c1[1], c1[2], c1[3]);
		cairo_pattern_add_color_stop_rgba(pat, 1.0, c2[0], c2[1], c2[2], c2[3]);
		break;
	case CAVA_ORIENT_BOTTOM:
	default:
		/* Base at the bottom uses color1, tips use color2. */
		cairo_pattern_add_color_stop_rgba(pat, 0.0, c2[0], c2[1], c2[2], c2[3]);
		cairo_pattern_add_color_stop_rgba(pat, 1.0, c1[0], c1[1], c1[2], c1[3]);
		break;
	}
	st->pattern = pat;
	st->pattern_w = width;
	st->pattern_h = height;
	return pat;
}

static void draw_bars(struct cava_state *st, cairo_t *cr, int width, int height) {
	double W = width;
	double H = height;
	if (W <= 0 || H <= 0 || st->bars <= 0) {
		return;
	}

	double slot = W / st->bars;
	double gap = st->gap;
	if (gap > slot * 0.9) {
		gap = slot * 0.9;
	}
	double bw = slot - gap;
	if (bw <= 0.0) {
		return;
	}

	cairo_new_path(cr);
	bool any = false;
	for (int i = 0; i < st->bars; i++) {
		double v = st->out[i] * st->length_scale;
		if (!(v > 0.004)) {
			continue;
		}
		if (st->length_clamp && v > 1.0) {
			v = 1.0;
		}
		double h = v * H;
		if (h < 1.0) {
			h = 1.0;
		}
		double x = i * slot + gap / 2.0;
		double y;
		switch (st->orientation) {
		case CAVA_ORIENT_TOP:
			y = 0.0;
			break;
		case CAVA_ORIENT_CENTER:
			y = (H - h) / 2.0;
			break;
		case CAVA_ORIENT_BOTTOM:
		default:
			y = H - h;
			break;
		}
		cairo_rectangle(cr, x, y, bw, h);
		any = true;
	}
	if (!any) {
		return;
	}
	if (st->color1 == st->color2) {
		cairo_set_source_u32(cr, st->color1);
	} else {
		cairo_set_source(cr, cava_pattern(st, width, height));
	}
	cairo_fill(cr);
}

static void cava_render(void *state, cairo_t *cr, int width, int height,
		const struct musebg_render_ctx *ctx) {
	struct cava_state *st = state;
	double now = (double)ctx->mono_ms;
	if (st->next_due_ms <= 0.0) {
		st->next_due_ms = now;
	}
	int n;
	if (st->channels == 2) {
		n = audio_read_stereo(st->audio, &st->cursor, st->chunk, st->spf);
	} else {
		n = audio_read(st->audio, &st->cursor, st->chunk, st->spf);
	}
	if (n > 0) {
		st->last_audio_ms = ctx->mono_ms;
		cava_execute(st->chunk, n * st->channels, st->raw, st->plan);
	} else if (st->last_audio_ms > 0 && ctx->mono_ms - st->last_audio_ms >= 120) {
		/* Sustained silence/pause: feed zeros so bars decay cleanly. */
		memset(st->chunk, 0, (size_t)st->spf * (size_t)st->channels * sizeof(double));
		cava_execute(st->chunk, st->spf * st->channels, st->raw, st->plan);
	} else if (st->last_audio_ms > 0) {
		/* Brief gap between capture chunks: avoid injecting zero-step clicks. */
		cava_execute(st->chunk, 0, st->raw, st->plan);
	}
	assemble_bars(st);
	st->next_due_ms += st->period_ms;
	if (st->next_due_ms <= now) {
		/* Skip missed frames instead of bursting after a stall or hide. */
		st->next_due_ms = now + st->period_ms;
	}
	draw_bars(st, cr, width, height);
}

static int64_t cava_next_timeout(void *state, int64_t mono_ms) {
	struct cava_state *st = state;
	if (st->next_due_ms <= 0.0) {
		return (int64_t)(st->period_ms + 0.5);
	}
	double delay = st->next_due_ms - (double)mono_ms;
	if (delay < 1.0) {
		return 1;
	}
	return (int64_t)(delay + 0.999);
}

const struct musebg_widget_ops cava_widget_ops = {
	.type = "cava",
	.needs_audio = true,
	.create = cava_create,
	.destroy = cava_destroy_state,
	.render = cava_render,
	.next_timeout_ms = cava_next_timeout,
};
