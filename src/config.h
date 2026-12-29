#ifndef MUSEBG_CONFIG_H
#define MUSEBG_CONFIG_H

#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <wayland-util.h>

#include "render.h"

struct kv_pair {
	char *key;
	char *value;
};

struct wallpaper_config {
	char *output;
	char *image_path;
	uint32_t color; /* 0xRRGGBBAA */
	bool has_color;
	enum bg_mode mode;
	struct wl_list link;
};

struct widget_config {
	char *name;
	char *type;
	char *output;
	char *x_spec;
	char *y_spec;
	char *w_spec;
	char *h_spec;
	struct kv_pair *props;
	size_t n_props;
	size_t cap_props;
	struct wl_list link;
};

struct audio_config {
	char *source; /* NULL/"auto": default sink monitor, "test": synthetic, "none": silence */
	int autosens;
	double noise_reduction;
	int low_cutoff;
	int high_cutoff;
	int scaling;
	int rate;
};

struct musebg_config {
	struct wl_list wallpapers;
	struct wl_list widgets;
	struct audio_config audio;
};

struct cli_options {
	const char *config_path;
	const char *preview_path;
	int preview_width;
	int preview_height;
	bool show_help;
	bool show_version;
};

void config_init(struct musebg_config *cfg);
void config_fini(struct musebg_config *cfg);
bool config_load_file(struct musebg_config *cfg, const char *path, bool required);
bool config_parse_args(struct musebg_config *cli_cfg, int argc, char **argv,
		struct cli_options *opts);
void config_merge_wallpapers(struct musebg_config *dst, struct musebg_config *src);

const char *config_prop(const struct widget_config *wc, const char *key,
		const char *fallback);
int config_prop_int(const struct widget_config *wc, const char *key, int fallback);
double config_prop_double(const struct widget_config *wc, const char *key,
		double fallback);
bool config_resolve_rect(const struct widget_config *wc, int out_w, int out_h,
		int *x, int *y, int *w, int *h);

struct wallpaper_config *config_find_wallpaper(struct musebg_config *cfg,
		const char *name, const char *identifier);

char *expand_path(const char *path);
void print_usage(FILE *out);

#endif
