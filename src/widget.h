#ifndef MUSEBG_WIDGET_H
#define MUSEBG_WIDGET_H

#include <cairo.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include <wayland-client.h>

#include "audio.h"
#include "config.h"
#include "wl.h"

/*
 * Runtime statistics maintained by the core event loop for the debug widget.
 * Updated in process_frame() before widgets are drawn, so the debug widget sees
 * the state of the current loop pass.
 */
struct musebg_debug_stats {
	int64_t mono_ms;        /* monotonic time of the current loop pass */
	uint64_t loop_count;    /* number of process_frame() passes */
	uint64_t render_count;  /* successful surface repaints */
	int64_t last_render_ms; /* monotonic time of the latest repaint, 0 = none */
	bool repainting;        /* the current pass has/had a repaint to perform */
	int pending;            /* repaint jobs due in the current pass */
	int outputs;            /* number of active outputs */
	int widgets;            /* number of widget instances across outputs */
	bool sway_connected;    /* sway IPC monitor is connected */
	bool sway_tiled;        /* visible workspace has a tiled window */
	bool audio;             /* audio capture stream was created */
};

struct musebg_host {
	struct musebg_audio *audio;
	const struct audio_config *audio_config;
	struct musebg_debug_stats debug;
};

struct musebg_render_ctx {
	int64_t mono_ms;
	time_t wall_time;
	double scale;
	const char *output_name;
};

/*
 * Widget modules implement this interface. The core handles the widget's
 * layer surface, optional background/rounded corners/padding, and scheduling.
 *
 * render() receives the content area size in logical pixels. The cairo context
 * already has the output scale applied and is clipped to the content area.
 *
 * next_timeout_ms() returns the delay until the next repaint in milliseconds,
 * or -1 when the widget is static and only needs to be drawn once.
 */
struct musebg_widget_ops {
	const char *type;
	/* True for widgets that need the audio capture stream (e.g. cava). */
	bool needs_audio;
	/* True for diagnostic widgets excluded from self-reported render/pending stats. */
	bool is_debug;
	void *(*create)(const struct widget_config *cfg, struct musebg_host *host);
	void (*destroy)(void *state);
	void (*render)(void *state, cairo_t *cr, int width, int height,
			const struct musebg_render_ctx *ctx);
	int64_t (*next_timeout_ms)(void *state, int64_t mono_ms);
};

const struct musebg_widget_ops *widget_ops_lookup(const char *type);

extern const struct musebg_widget_ops cava_widget_ops;
extern const struct musebg_widget_ops clock_widget_ops;
extern const struct musebg_widget_ops date_widget_ops;
extern const struct musebg_widget_ops calendar_widget_ops;
extern const struct musebg_widget_ops image_widget_ops;
extern const struct musebg_widget_ops debug_widget_ops;

struct widget_instance {
	struct widget_config *cfg;
	const struct musebg_widget_ops *ops;
	void *state;
	struct musebg_host *host;
	char *output_name;
	int scale;

	int x;
	int y;
	int width;
	int height;

	bool has_bg;
	uint32_t bg_rgba;
	double radius;
	double padding;

	struct layer_surface surface;
	bool configured;
	bool closed;
	bool suppressed;
	int64_t clear_retry_at_ms;
	int64_t deadline_ms;

	struct wl_list link;
};

bool widget_instance_prepare(struct widget_instance *wi, struct widget_config *cfg,
		struct musebg_host *host, const char *output_name, int out_width,
		int out_height, int scale);
bool widget_instance_realize(struct widget_instance *wi,
		struct wl_compositor *compositor,
		struct zwlr_layer_shell_v1 *layer_shell, struct wl_output *wl_output);
bool widget_instance_render(struct widget_instance *wi, struct wl_shm *shm,
		int64_t mono_ms, time_t wall_time);
bool widget_instance_clear(struct widget_instance *wi, struct wl_shm *shm);
void widget_instance_draw(struct widget_instance *wi, cairo_t *cr, int width,
		int height, const struct musebg_render_ctx *ctx);
void widget_instance_destroy(struct widget_instance *wi);

#endif
