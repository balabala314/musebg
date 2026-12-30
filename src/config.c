#include "config.h"
#include "log.h"

#include <ctype.h>
#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cavacore.h"

static void audio_config_init(struct audio_config *audio) {
	memset(audio, 0, sizeof(*audio));
	audio->source = NULL;
	audio->autosens = 1;
	audio->noise_reduction = 0.77;
	audio->low_cutoff = 50;
	audio->high_cutoff = 10000;
	audio->scaling = CAVA_SCALING_LINEAR;
	audio->rate = 44100;
}

static void audio_config_fini(struct audio_config *audio) {
	free(audio->source);
	audio->source = NULL;
}

void config_init(struct musebg_config *cfg) {
	memset(cfg, 0, sizeof(*cfg));
	wl_list_init(&cfg->wallpapers);
	wl_list_init(&cfg->widgets);
	audio_config_init(&cfg->audio);
}

static void widget_config_free(struct widget_config *wc) {
	free(wc->name);
	free(wc->type);
	free(wc->output);
	free(wc->x_spec);
	free(wc->y_spec);
	free(wc->w_spec);
	free(wc->h_spec);
	for (size_t i = 0; i < wc->n_props; i++) {
		free(wc->props[i].key);
		free(wc->props[i].value);
	}
	free(wc->props);
	free(wc);
}

void config_fini(struct musebg_config *cfg) {
	struct wallpaper_config *wp, *wp_tmp;
	wl_list_for_each_safe(wp, wp_tmp, &cfg->wallpapers, link) {
		wl_list_remove(&wp->link);
		free(wp->output);
		free(wp->image_path);
		free(wp);
	}
	struct widget_config *wc, *wc_tmp;
	wl_list_for_each_safe(wc, wc_tmp, &cfg->widgets, link) {
		wl_list_remove(&wc->link);
		widget_config_free(wc);
	}
	audio_config_fini(&cfg->audio);
}

char *expand_path(const char *path) {
	if (!path) {
		return NULL;
	}
	if (path[0] != '~') {
		return strdup(path);
	}
	if (path[1] != '\0' && path[1] != '/') {
		return strdup(path);
	}
	const char *home = getenv("HOME");
	if (!home || !*home) {
		return strdup(path);
	}
	size_t home_len = strlen(home);
	const char *rest = path + 1;
	size_t len = home_len + strlen(rest) + 1;
	char *result = malloc(len);
	if (!result) {
		return NULL;
	}
	snprintf(result, len, "%s%s", home, rest);
	return result;
}

static void strip_inline_comment(char *value) {
	for (char *p = value; *p; p++) {
		if ((*p == '#' || *p == ';') && p > value &&
				isspace((unsigned char)p[-1])) {
			*p = '\0';
			break;
		}
	}
	size_t len = strlen(value);
	while (len > 0 && isspace((unsigned char)value[len - 1])) {
		value[--len] = '\0';
	}
}

static char *trim(char *s) {
	while (*s && isspace((unsigned char)*s)) {
		s++;
	}
	size_t len = strlen(s);
	while (len > 0 && isspace((unsigned char)s[len - 1])) {
		s[--len] = '\0';
	}
	return s;
}

static struct wallpaper_config *get_or_add_wallpaper(struct musebg_config *cfg,
		const char *output) {
	struct wallpaper_config *wp;
	wl_list_for_each(wp, &cfg->wallpapers, link) {
		if (strcmp(wp->output, output) == 0) {
			return wp;
		}
	}
	wp = calloc(1, sizeof(*wp));
	if (!wp) {
		return NULL;
	}
	wp->output = strdup(output);
	wp->color = 0x000000FF;
	wp->mode = BG_MODE_INVALID;
	wl_list_insert(cfg->wallpapers.prev, &wp->link);
	return wp;
}

static struct widget_config *add_widget(struct musebg_config *cfg, const char *name) {
	struct widget_config *wc = calloc(1, sizeof(*wc));
	if (!wc) {
		return NULL;
	}
	wc->name = strdup(name);
	wc->type = NULL;
	wc->output = NULL;
	wl_list_insert(cfg->widgets.prev, &wc->link);
	return wc;
}

static void widget_add_prop(struct widget_config *wc, const char *key, const char *value) {
	if (wc->n_props == wc->cap_props) {
		size_t cap = wc->cap_props ? wc->cap_props * 2 : 8;
		struct kv_pair *props = realloc(wc->props, cap * sizeof(*props));
		if (!props) {
			return;
		}
		wc->props = props;
		wc->cap_props = cap;
	}
	char *k = strdup(key);
	char *v = strdup(value);
	if (!k || !v) {
		free(k);
		free(v);
		return;
	}
	wc->props[wc->n_props].key = k;
	wc->props[wc->n_props].value = v;
	wc->n_props++;
}

static void resolve_path_relative_to_config(char **path_ptr, const char *config_path) {
	if (!path_ptr || !*path_ptr || !**path_ptr) {
		return;
	}
	const char *p = *path_ptr;
	if (p[0] == '/' || p[0] == '~') {
		return;
	}
	const char *slash = strrchr(config_path, '/');
	if (!slash) {
		return;
	}
	size_t dir_len = (size_t)(slash - config_path);
	if (dir_len == 0) {
		dir_len = 1; /* config file lives in the root directory */
	}
	size_t path_len = strlen(p);
	char *full = malloc(dir_len + 1 + path_len + 1);
	if (!full) {
		return;
	}
	memcpy(full, config_path, dir_len);
	if (full[dir_len - 1] != '/') {
		full[dir_len++] = '/';
	}
	memcpy(full + dir_len, p, path_len + 1);
	free(*path_ptr);
	*path_ptr = full;
}

static void set_string(char **dst, const char *value) {
	char *copy = strdup(value);
	if (!copy) {
		return;
	}
	free(*dst);
	*dst = copy;
}

static bool parse_int(const char *value, int *out) {
	char *end = NULL;
	errno = 0;
	long v = strtol(value, &end, 10);
	if (end == value || errno != 0 || v < INT_MIN || v > INT_MAX) {
		return false;
	}
	while (*end && isspace((unsigned char)*end)) {
		end++;
	}
	if (*end != '\0') {
		return false;
	}
	*out = (int)v;
	return true;
}

static bool parse_double(const char *value, double *out) {
	char *end = NULL;
	errno = 0;
	double v = strtod(value, &end);
	if (end == value || errno != 0 || v < INT_MIN || v > INT_MAX) {
		return false;
	}
	while (*end && isspace((unsigned char)*end)) {
		end++;
	}
	if (*end != '\0') {
		return false;
	}
	*out = v;
	return true;
}

static void audio_set_prop(struct musebg_config *cfg, const char *key, const char *value,
		const char *path, int lineno) {
	struct audio_config *a = &cfg->audio;
	if (strcmp(key, "source") == 0) {
		set_string(&a->source, value);
	} else if (strcmp(key, "autosens") == 0) {
		int v;
		if (parse_int(value, &v)) {
			a->autosens = v ? 1 : 0;
		} else {
			musebg_log(MUSEBG_LOG_ERROR, "%s:%d: invalid autosens '%s'",
					path, lineno, value);
		}
	} else if (strcmp(key, "noise_reduction") == 0) {
		double v;
		if (parse_double(value, &v)) {
			if (v < 0.0) {
				v = 0.0;
			} else if (v > 1.0) {
				v = 1.0;
			}
			a->noise_reduction = v;
		} else {
			musebg_log(MUSEBG_LOG_ERROR, "%s:%d: invalid noise_reduction '%s'",
					path, lineno, value);
		}
	} else if (strcmp(key, "low_cutoff") == 0) {
		int v;
		if (parse_int(value, &v)) {
			a->low_cutoff = v;
		} else {
			musebg_log(MUSEBG_LOG_ERROR, "%s:%d: invalid low_cutoff '%s'",
					path, lineno, value);
		}
	} else if (strcmp(key, "high_cutoff") == 0) {
		int v;
		if (parse_int(value, &v)) {
			a->high_cutoff = v;
		} else {
			musebg_log(MUSEBG_LOG_ERROR, "%s:%d: invalid high_cutoff '%s'",
					path, lineno, value);
		}
	} else if (strcmp(key, "scaling") == 0) {
		if (strcmp(value, "linear") == 0) {
			a->scaling = CAVA_SCALING_LINEAR;
		} else if (strcmp(value, "decibel") == 0) {
			a->scaling = CAVA_SCALING_DECIBEL;
		} else {
			musebg_log(MUSEBG_LOG_ERROR, "%s:%d: invalid scaling '%s' "
					"(expected linear or decibel)", path, lineno, value);
		}
	} else if (strcmp(key, "rate") == 0) {
		int v;
		if (parse_int(value, &v) && v >= 8000 && v <= 192000) {
			a->rate = v;
		} else {
			musebg_log(MUSEBG_LOG_ERROR, "%s:%d: invalid rate '%s'",
					path, lineno, value);
		}
	} else {
		musebg_log(MUSEBG_LOG_ERROR, "%s:%d: unknown audio option '%s'",
				path, lineno, key);
	}
}

static void wallpaper_set_prop(struct wallpaper_config *wp, const char *key,
		const char *value, const char *path, int lineno) {
	if (strcmp(key, "image") == 0) {
		set_string(&wp->image_path, value);
	} else if (strcmp(key, "color") == 0) {
		uint32_t rgba;
		if (musebg_parse_color(value, &rgba)) {
			wp->color = (rgba & 0xFFFFFF00u) | 0xFFu;
			wp->has_color = true;
		} else {
			musebg_log(MUSEBG_LOG_ERROR, "%s:%d: invalid color '%s'",
					path, lineno, value);
		}
	} else if (strcmp(key, "mode") == 0) {
		enum bg_mode mode = musebg_parse_bg_mode(value);
		if (mode != BG_MODE_INVALID) {
			wp->mode = mode;
		} else {
			musebg_log(MUSEBG_LOG_ERROR, "%s:%d: invalid mode '%s'",
					path, lineno, value);
		}
	} else {
		musebg_log(MUSEBG_LOG_ERROR, "%s:%d: unknown wallpaper option '%s'",
				path, lineno, key);
	}
}

bool config_load_file(struct musebg_config *cfg, const char *path, bool required) {
	FILE *file = fopen(path, "r");
	if (!file) {
		if (required) {
			musebg_log(MUSEBG_LOG_ERROR, "cannot open config file '%s': %s",
					path, strerror(errno));
			return false;
		}
		musebg_log(MUSEBG_LOG_DEBUG, "config file '%s' not found, using defaults", path);
		return true;
	}

	enum {
		SEC_NONE,
		SEC_WALLPAPER,
		SEC_WIDGET,
		SEC_AUDIO,
		SEC_IGNORE,
	} section = SEC_NONE;
	struct wallpaper_config *cur_wp = NULL;
	struct widget_config *cur_wc = NULL;

	char *line = NULL;
	size_t cap = 0;
	ssize_t nread;
	int lineno = 0;
	bool ok = true;

	while ((nread = getline(&line, &cap, file)) != -1) {
		lineno++;
		if (nread > 0 && line[nread - 1] == '\n') {
			line[--nread] = '\0';
		}
		if (nread > 0 && line[nread - 1] == '\r') {
			line[--nread] = '\0';
		}
		char *p = trim(line);
		if (*p == '\0' || *p == '#' || *p == ';') {
			continue;
		}

		if (*p == '[') {
			char *close = strchr(p, ']');
			if (!close) {
				musebg_log(MUSEBG_LOG_ERROR, "%s:%d: malformed section header",
						path, lineno);
				ok = false;
				continue;
			}
			*close = '\0';
			char *name = trim(p + 1);
			section = SEC_NONE;
			cur_wp = NULL;
			cur_wc = NULL;

			if (strcmp(name, "wallpaper") == 0) {
				cur_wp = get_or_add_wallpaper(cfg, "*");
				section = SEC_WALLPAPER;
			} else if (strncmp(name, "wallpaper.", 10) == 0) {
				const char *out = name + 10;
				if (!*out) {
					musebg_log(MUSEBG_LOG_ERROR, "%s:%d: empty output name "
							"in section [%s]", path, lineno, name);
					ok = false;
					continue;
				}
				cur_wp = get_or_add_wallpaper(cfg, out);
				section = SEC_WALLPAPER;
			} else if (strncmp(name, "widget.", 7) == 0) {
				const char *wname = name + 7;
				if (!*wname) {
					musebg_log(MUSEBG_LOG_ERROR, "%s:%d: empty widget name "
							"in section [%s]", path, lineno, name);
					ok = false;
					continue;
				}
				cur_wc = add_widget(cfg, wname);
				section = SEC_WIDGET;
			} else if (strcmp(name, "audio") == 0) {
				section = SEC_AUDIO;
			} else if (strcmp(name, "general") == 0) {
				section = SEC_IGNORE;
			} else {
				musebg_log(MUSEBG_LOG_ERROR, "%s:%d: unknown section [%s]",
						path, lineno, name);
				section = SEC_IGNORE;
			}
			continue;
		}

		char *eq = strchr(p, '=');
		if (!eq) {
			musebg_log(MUSEBG_LOG_ERROR, "%s:%d: expected key = value", path, lineno);
			ok = false;
			continue;
		}
		*eq = '\0';
		char *key = trim(p);
		char *value = trim(eq + 1);
		strip_inline_comment(value);
		if (!*key) {
			musebg_log(MUSEBG_LOG_ERROR, "%s:%d: empty key", path, lineno);
			ok = false;
			continue;
		}

		switch (section) {
		case SEC_WALLPAPER:
			if (cur_wp) {
				wallpaper_set_prop(cur_wp, key, value, path, lineno);
			}
			break;
		case SEC_WIDGET:
			if (cur_wc) {
				if (strcmp(key, "type") == 0) {
					set_string(&cur_wc->type, value);
				} else if (strcmp(key, "output") == 0) {
					set_string(&cur_wc->output, value);
				} else if (strcmp(key, "x") == 0) {
					set_string(&cur_wc->x_spec, value);
				} else if (strcmp(key, "y") == 0) {
					set_string(&cur_wc->y_spec, value);
				} else if (strcmp(key, "w") == 0) {
					set_string(&cur_wc->w_spec, value);
				} else if (strcmp(key, "h") == 0) {
					set_string(&cur_wc->h_spec, value);
				} else {
					widget_add_prop(cur_wc, key, value);
				}
			}
			break;
		case SEC_AUDIO:
			audio_set_prop(cfg, key, value, path, lineno);
			break;
		case SEC_IGNORE:
			break;
		case SEC_NONE:
			musebg_log(MUSEBG_LOG_ERROR, "%s:%d: option outside of a section",
					path, lineno);
			ok = false;
			break;
		}
	}
	free(line);
	fclose(file);

	struct wallpaper_config *wp;
	wl_list_for_each(wp, &cfg->wallpapers, link) {
		resolve_path_relative_to_config(&wp->image_path, path);
	}
	struct widget_config *wc;
	wl_list_for_each(wc, &cfg->widgets, link) {
		for (size_t i = 0; i < wc->n_props; i++) {
			if (strcmp(wc->props[i].key, "image") == 0) {
				resolve_path_relative_to_config(&wc->props[i].value, path);
			}
		}
	}
	wl_list_for_each(wc, &cfg->widgets, link) {
		if (!wc->type) {
			set_string(&wc->type, wc->name);
		}
		if (!wc->output) {
			set_string(&wc->output, "*");
		}
		if (!wc->x_spec) {
			set_string(&wc->x_spec, "0");
		}
		if (!wc->y_spec) {
			set_string(&wc->y_spec, "0");
		}
	}
	return ok;
}

bool config_parse_args(struct musebg_config *cli_cfg, int argc, char **argv,
		struct cli_options *opts) {
	memset(opts, 0, sizeof(*opts));
	opts->preview_width = 1920;
	opts->preview_height = 1080;

	enum {
		OPT_CONFIG = 1000,
		OPT_PREVIEW,
		OPT_SIZE,
	};
	static const struct option long_options[] = {
		{"color", required_argument, NULL, 'c'},
		{"help", no_argument, NULL, 'h'},
		{"image", required_argument, NULL, 'i'},
		{"mode", required_argument, NULL, 'm'},
		{"output", required_argument, NULL, 'o'},
		{"version", no_argument, NULL, 'v'},
		{"config", required_argument, NULL, OPT_CONFIG},
		{"preview", required_argument, NULL, OPT_PREVIEW},
		{"size", required_argument, NULL, OPT_SIZE},
		{0, 0, 0, 0},
	};

	const char *cur_output = "*";
	bool ok = true;

	int c;
	while ((c = getopt_long(argc, argv, "c:hi:m:o:v", long_options, NULL)) != -1) {
		switch (c) {
		case 'c': {
			uint32_t rgba;
			if (!musebg_parse_color(optarg, &rgba)) {
				musebg_log(MUSEBG_LOG_ERROR, "%s is not a valid color "
						"(expected rrggbb or #rrggbb)", optarg);
				ok = false;
				break;
			}
			struct wallpaper_config *wp = get_or_add_wallpaper(cli_cfg, cur_output);
			wp->color = (rgba & 0xFFFFFF00u) | 0xFFu;
			wp->has_color = true;
			break;
		}
		case 'i': {
			struct wallpaper_config *wp = get_or_add_wallpaper(cli_cfg, cur_output);
			set_string(&wp->image_path, optarg);
			break;
		}
		case 'm': {
			enum bg_mode mode = musebg_parse_bg_mode(optarg);
			if (mode == BG_MODE_INVALID) {
				musebg_log(MUSEBG_LOG_ERROR, "invalid background mode '%s' "
						"(expected stretch, fill, fit, center or tile)", optarg);
				ok = false;
				break;
			}
			struct wallpaper_config *wp = get_or_add_wallpaper(cli_cfg, cur_output);
			wp->mode = mode;
			break;
		}
		case 'o':
			cur_output = optarg;
			break;
		case OPT_CONFIG:
			opts->config_path = optarg;
			break;
		case OPT_PREVIEW:
			opts->preview_path = optarg;
			break;
		case OPT_SIZE: {
			int w = 0, h = 0;
			char trailing = 0;
			if (sscanf(optarg, "%dx%d%c", &w, &h, &trailing) != 2 || w <= 0 || h <= 0) {
				musebg_log(MUSEBG_LOG_ERROR, "invalid size '%s' "
						"(expected WIDTHxHEIGHT, e.g. 1920x1080)", optarg);
				ok = false;
				break;
			}
			opts->preview_width = w;
			opts->preview_height = h;
			break;
		}
		case 'v':
			opts->show_version = true;
			break;
		case 'h':
			opts->show_help = true;
			break;
		default:
			ok = false;
			opts->show_help = true;
			break;
		}
	}

	if (optind < argc) {
		musebg_log(MUSEBG_LOG_ERROR, "unexpected argument '%s'", argv[optind]);
		ok = false;
		opts->show_help = true;
	}
	return ok;
}

static void merge_wallpaper(struct wallpaper_config *dst, const struct wallpaper_config *src) {
	if (src->image_path) {
		set_string(&dst->image_path, src->image_path);
	}
	if (src->has_color) {
		dst->color = src->color;
		dst->has_color = true;
	}
	if (src->mode != BG_MODE_INVALID) {
		dst->mode = src->mode;
	}
}

void config_merge_wallpapers(struct musebg_config *dst, struct musebg_config *src) {
	struct wallpaper_config *wp;
	wl_list_for_each(wp, &src->wallpapers, link) {
		struct wallpaper_config *existing = NULL;
		struct wallpaper_config *tmp;
		wl_list_for_each(tmp, &dst->wallpapers, link) {
			if (strcmp(tmp->output, wp->output) == 0) {
				existing = tmp;
				break;
			}
		}
		if (existing) {
			merge_wallpaper(existing, wp);
		} else {
			struct wallpaper_config *copy = get_or_add_wallpaper(dst, wp->output);
			if (copy) {
				merge_wallpaper(copy, wp);
			}
		}
	}
}

struct wallpaper_config *config_find_wallpaper(struct musebg_config *cfg,
		const char *name, const char *identifier) {
	struct wallpaper_config *wp;
	struct wallpaper_config *fallback = NULL;
	if (name) {
		wl_list_for_each(wp, &cfg->wallpapers, link) {
			if (strcmp(wp->output, name) == 0) {
				return wp;
			}
		}
	}
	if (identifier) {
		wl_list_for_each(wp, &cfg->wallpapers, link) {
			if (strcmp(wp->output, identifier) == 0) {
				return wp;
			}
		}
	}
	wl_list_for_each(wp, &cfg->wallpapers, link) {
		if (strcmp(wp->output, "*") == 0) {
			fallback = wp;
			break;
		}
	}
	return fallback;
}

const char *config_prop(const struct widget_config *wc, const char *key,
		const char *fallback) {
	if (!wc) {
		return fallback;
	}
	for (size_t i = wc->n_props; i > 0; i--) {
		if (strcmp(wc->props[i - 1].key, key) == 0) {
			return wc->props[i - 1].value;
		}
	}
	return fallback;
}

int config_prop_int(const struct widget_config *wc, const char *key, int fallback) {
	const char *value = config_prop(wc, key, NULL);
	if (!value) {
		return fallback;
	}
	int v;
	if (!parse_int(value, &v)) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': invalid integer for '%s': '%s'",
				wc->name, key, value);
		return fallback;
	}
	return v;
}

double config_prop_double(const struct widget_config *wc, const char *key,
		double fallback) {
	const char *value = config_prop(wc, key, NULL);
	if (!value) {
		return fallback;
	}
	double v;
	if (!parse_double(value, &v)) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': invalid number for '%s': '%s'",
				wc->name, key, value);
		return fallback;
	}
	return v;
}

struct dim_spec {
	double value;
	bool percent;
	bool valid;
};

static struct dim_spec parse_dim(const char *spec) {
	struct dim_spec d = {0};
	if (!spec) {
		return d;
	}
	const char *p = spec;
	while (*p && isspace((unsigned char)*p)) {
		p++;
	}
	char *end = NULL;
	errno = 0;
	double v = strtod(p, &end);
	if (end == p || errno != 0) {
		return d;
	}
	while (*end && isspace((unsigned char)*end)) {
		end++;
	}
	if (*end == '%') {
		d.percent = true;
		end++;
	}
	while (*end && isspace((unsigned char)*end)) {
		end++;
	}
	if (*end != '\0') {
		return d;
	}
	d.value = v;
	d.valid = true;
	return d;
}

static double dim_to_px(struct dim_spec d, double total) {
	return d.percent ? d.value / 100.0 * total : d.value;
}

bool config_resolve_rect(const struct widget_config *wc, int out_w, int out_h,
		int *x_out, int *y_out, int *w_out, int *h_out) {
	if (out_w <= 0 || out_h <= 0) {
		return false;
	}
	if (!wc->w_spec || !wc->h_spec) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': both 'w' and 'h' are required",
				wc->name);
		return false;
	}
	struct dim_spec xs = parse_dim(wc->x_spec ? wc->x_spec : "0");
	struct dim_spec ys = parse_dim(wc->y_spec ? wc->y_spec : "0");
	struct dim_spec ws = parse_dim(wc->w_spec);
	struct dim_spec hs = parse_dim(wc->h_spec);
	if (!xs.valid || !ys.valid || !ws.valid || !hs.valid) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': invalid geometry "
				"(x=%s y=%s w=%s h=%s)", wc->name,
				wc->x_spec ? wc->x_spec : "0",
				wc->y_spec ? wc->y_spec : "0",
				wc->w_spec ? wc->w_spec : "?",
				wc->h_spec ? wc->h_spec : "?");
		return false;
	}
	double wpx = dim_to_px(ws, out_w);
	double hpx = dim_to_px(hs, out_h);
	if (wpx <= 0 || hpx <= 0) {
		musebg_log(MUSEBG_LOG_ERROR, "widget '%s': size must be positive (w=%s h=%s)",
				wc->name, wc->w_spec, wc->h_spec);
		return false;
	}
	if (wpx > out_w) {
		wpx = out_w;
	}
	if (hpx > out_h) {
		hpx = out_h;
	}
	int w = (int)lround(wpx);
	int h = (int)lround(hpx);
	if (w < 1) {
		w = 1;
	}
	if (h < 1) {
		h = 1;
	}

	double xpx = dim_to_px(xs, out_w);
	if (xs.value < 0) {
		/* Negative offset: gap between the widget and the right edge. */
		xpx = out_w - w + xpx;
	}
	double ypx = dim_to_px(ys, out_h);
	if (ys.value < 0) {
		/* Negative offset: gap between the widget and the bottom edge. */
		ypx = out_h - h + ypx;
	}
	int x = (int)lround(xpx);
	int y = (int)lround(ypx);
	if (x < 0) {
		x = 0;
	}
	if (y < 0) {
		y = 0;
	}
	if (x > out_w - w) {
		x = out_w - w;
	}
	if (y > out_h - h) {
		y = out_h - h;
	}

	*x_out = x;
	*y_out = y;
	*w_out = w;
	*h_out = h;
	return true;
}

void print_usage(FILE *out) {
	fprintf(out,
		"Usage: musebg [options...]\n"
		"\n"
		"Wallpaper options (override the config file):\n"
		"  -c, --color RRGGBB     Set the background color.\n"
		"  -i, --image <path>     Set the background image.\n"
		"  -m, --mode <mode>      Image mode: stretch, fill, fit, center, tile.\n"
		"  -o, --output <name>    Output for the following wallpaper options.\n"
		"\n"
		"General options:\n"
		"      --config <path>    Config file (default: ~/.config/musebg/config).\n"
		"      --preview <path>   Render a PNG preview instead of a Wayland surface.\n"
		"      --size WxH         Preview size (default: 1920x1080).\n"
		"  -h, --help             Show this help message and quit.\n"
		"  -v, --version          Show the version number and quit.\n");
}
