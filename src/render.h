#ifndef MUSEBG_RENDER_H
#define MUSEBG_RENDER_H

#include <cairo.h>
#include <pango/pangocairo.h>
#include <stdbool.h>
#include <stdint.h>

enum bg_mode {
	BG_MODE_STRETCH,
	BG_MODE_FILL,
	BG_MODE_FIT,
	BG_MODE_CENTER,
	BG_MODE_TILE,
	BG_MODE_INVALID,
};

enum text_align {
	TEXT_ALIGN_LEFT,
	TEXT_ALIGN_CENTER,
	TEXT_ALIGN_RIGHT,
};

enum text_valign {
	TEXT_VALIGN_TOP,
	TEXT_VALIGN_MIDDLE,
	TEXT_VALIGN_BOTTOM,
};

/* Parse #rrggbb, rrggbb, #rrggbbaa or rrggbbaa into 0xRRGGBBAA. */
bool musebg_parse_color(const char *spec, uint32_t *rgba);
void cairo_set_source_u32(cairo_t *cr, uint32_t rgba);

enum bg_mode musebg_parse_bg_mode(const char *name);
const char *bg_mode_to_string(enum bg_mode mode);

cairo_surface_t *musebg_load_image(const char *path);
void musebg_render_image(cairo_t *cr, cairo_surface_t *image, enum bg_mode mode,
		int width, int height, double alpha);
void musebg_rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r);

PangoLayout *musebg_text_layout(cairo_t *cr, const char *font, double font_size);
/* Returns a layout whose font is shrunk (if needed) so the text fits max_width. */
PangoLayout *musebg_text_layout_fit(cairo_t *cr, const char *text, const char *font,
		double font_size, double max_width);
void musebg_text_measure(PangoLayout *layout, const char *text, double *w, double *h);
void musebg_text_draw(cairo_t *cr, PangoLayout *layout, double x, double y, uint32_t rgba);
void musebg_text_draw_box(cairo_t *cr, const char *text, const char *font, double font_size,
		uint32_t rgba, double x, double y, double box_w, double box_h,
		enum text_align halign, enum text_valign valign);

/* Milliseconds until the next wall-clock boundary. */
int64_t musebg_ms_until_next_second(void);
int64_t musebg_ms_until_next_minute(void);
int64_t musebg_ms_until_next_midnight(void);

#endif
