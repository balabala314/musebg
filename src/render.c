#include "render.h"
#include "log.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if HAVE_GDK_PIXBUF
#include <gdk-pixbuf/gdk-pixbuf.h>
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

bool musebg_parse_color(const char *spec, uint32_t *rgba) {
	if (!spec) {
		return false;
	}
	if (*spec == '#') {
		spec++;
	}

	size_t len = strlen(spec);
	if (len != 6 && len != 8) {
		return false;
	}
	for (size_t i = 0; i < len; i++) {
		if (!isxdigit((unsigned char)spec[i])) {
			return false;
		}
	}

	uint32_t val = (uint32_t)strtoul(spec, NULL, 16);
	if (len == 6) {
		val = (val << 8) | 0xFF;
	}
	*rgba = val;
	return true;
}

void cairo_set_source_u32(cairo_t *cr, uint32_t rgba) {
	cairo_set_source_rgba(cr,
			((rgba >> 24) & 0xFF) / 255.0,
			((rgba >> 16) & 0xFF) / 255.0,
			((rgba >> 8) & 0xFF) / 255.0,
			(rgba & 0xFF) / 255.0);
}

enum bg_mode musebg_parse_bg_mode(const char *name) {
	if (!name) {
		return BG_MODE_INVALID;
	}
	if (strcmp(name, "stretch") == 0) {
		return BG_MODE_STRETCH;
	} else if (strcmp(name, "fill") == 0) {
		return BG_MODE_FILL;
	} else if (strcmp(name, "fit") == 0) {
		return BG_MODE_FIT;
	} else if (strcmp(name, "center") == 0) {
		return BG_MODE_CENTER;
	} else if (strcmp(name, "tile") == 0) {
		return BG_MODE_TILE;
	}
	return BG_MODE_INVALID;
}

#if HAVE_GDK_PIXBUF
static cairo_surface_t *gdk_cairo_image_surface_create_from_pixbuf(const GdkPixbuf *gdkbuf) {
	int chan = gdk_pixbuf_get_n_channels(gdkbuf);
	if (chan < 3) {
		return NULL;
	}
	const guint8 *gdkpix = gdk_pixbuf_read_pixels(gdkbuf);
	if (!gdkpix) {
		return NULL;
	}
	gint w = gdk_pixbuf_get_width(gdkbuf);
	gint h = gdk_pixbuf_get_height(gdkbuf);
	int stride = gdk_pixbuf_get_rowstride(gdkbuf);

	cairo_format_t fmt = (chan == 3) ? CAIRO_FORMAT_RGB24 : CAIRO_FORMAT_ARGB32;
	cairo_surface_t *cs = cairo_image_surface_create(fmt, w, h);
	if (cairo_surface_status(cs) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(cs);
		return NULL;
	}
	cairo_surface_flush(cs);

	int cstride = cairo_image_surface_get_stride(cs);
	unsigned char *cpix = cairo_image_surface_get_data(cs);

	if (chan == 3) {
		for (int i = h; i; --i) {
			const guint8 *gp = gdkpix;
			unsigned char *cp = cpix;
			const guint8 *end = gp + 3 * w;
			while (gp < end) {
#if G_BYTE_ORDER == G_LITTLE_ENDIAN
				cp[0] = gp[2];
				cp[1] = gp[1];
				cp[2] = gp[0];
#else
				cp[1] = gp[0];
				cp[2] = gp[1];
				cp[3] = gp[2];
#endif
				gp += 3;
				cp += 4;
			}
			gdkpix += stride;
			cpix += cstride;
		}
	} else {
#define PREMUL_ALPHA(x, a, b, z) \
	G_STMT_START { z = (a) * (b) + 0x80; x = (z + (z >> 8)) >> 8; } \
	G_STMT_END
		for (int i = h; i; --i) {
			const guint8 *gp = gdkpix;
			unsigned char *cp = cpix;
			const guint8 *end = gp + 4 * w;
			guint z1, z2, z3;
			while (gp < end) {
#if G_BYTE_ORDER == G_LITTLE_ENDIAN
				PREMUL_ALPHA(cp[0], gp[2], gp[3], z1);
				PREMUL_ALPHA(cp[1], gp[1], gp[3], z2);
				PREMUL_ALPHA(cp[2], gp[0], gp[3], z3);
				cp[3] = gp[3];
#else
				PREMUL_ALPHA(cp[1], gp[0], gp[3], z1);
				PREMUL_ALPHA(cp[2], gp[1], gp[3], z2);
				PREMUL_ALPHA(cp[3], gp[2], gp[3], z3);
				cp[0] = gp[3];
#endif
				gp += 4;
				cp += 4;
			}
			gdkpix += stride;
			cpix += cstride;
		}
#undef PREMUL_ALPHA
	}
	cairo_surface_mark_dirty(cs);
	return cs;
}
#endif

const char *bg_mode_to_string(enum bg_mode mode) {
	switch (mode) {
	case BG_MODE_STRETCH:
		return "stretch";
	case BG_MODE_FILL:
		return "fill";
	case BG_MODE_FIT:
		return "fit";
	case BG_MODE_CENTER:
		return "center";
	case BG_MODE_TILE:
		return "tile";
	default:
		return "invalid";
	}
}

cairo_surface_t *musebg_load_image(const char *path) {
	if (!path || !*path) {
		return NULL;
	}
	cairo_surface_t *image = NULL;
#if HAVE_GDK_PIXBUF
	GError *err = NULL;
	GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file(path, &err);
	if (!pixbuf) {
		musebg_log(MUSEBG_LOG_ERROR, "failed to load image '%s': %s", path,
				err ? err->message : "unknown error");
		if (err) {
			g_error_free(err);
		}
		return NULL;
	}
	GdkPixbuf *oriented = gdk_pixbuf_apply_embedded_orientation(pixbuf);
	g_object_unref(pixbuf);
	image = gdk_cairo_image_surface_create_from_pixbuf(oriented);
	g_object_unref(oriented);
#else
	image = cairo_image_surface_create_from_png(path);
#endif
	if (!image || cairo_surface_status(image) != CAIRO_STATUS_SUCCESS) {
		musebg_log(MUSEBG_LOG_ERROR, "failed to read image '%s': %s", path,
				image ? cairo_status_to_string(cairo_surface_status(image))
				      : "out of memory");
		if (image) {
			cairo_surface_destroy(image);
		}
		return NULL;
	}
	return image;
}

void musebg_render_image(cairo_t *cr, cairo_surface_t *image, enum bg_mode mode,
		int width, int height, double alpha) {
	if (!image || width <= 0 || height <= 0) {
		return;
	}
	if (alpha < 0.0) {
		alpha = 0.0;
	} else if (alpha > 1.0) {
		alpha = 1.0;
	}

	double img_w = cairo_image_surface_get_width(image);
	double img_h = cairo_image_surface_get_height(image);
	if (img_w <= 0 || img_h <= 0) {
		return;
	}

	cairo_save(cr);
	switch (mode) {
	case BG_MODE_STRETCH:
		cairo_scale(cr, (double)width / img_w, (double)height / img_h);
		cairo_set_source_surface(cr, image, 0, 0);
		break;
	case BG_MODE_FILL: {
		double window_ratio = (double)width / height;
		double img_ratio = img_w / img_h;
		if (window_ratio > img_ratio) {
			double scale = (double)width / img_w;
			cairo_scale(cr, scale, scale);
			cairo_set_source_surface(cr, image,
					0, (double)height / 2 / scale - img_h / 2);
		} else {
			double scale = (double)height / img_h;
			cairo_scale(cr, scale, scale);
			cairo_set_source_surface(cr, image,
					(double)width / 2 / scale - img_w / 2, 0);
		}
		break;
	}
	case BG_MODE_FIT: {
		double window_ratio = (double)width / height;
		double img_ratio = img_w / img_h;
		if (window_ratio > img_ratio) {
			double scale = (double)height / img_h;
			cairo_scale(cr, scale, scale);
			cairo_set_source_surface(cr, image,
					(double)width / 2 / scale - img_w / 2, 0);
		} else {
			double scale = (double)width / img_w;
			cairo_scale(cr, scale, scale);
			cairo_set_source_surface(cr, image,
					0, (double)height / 2 / scale - img_h / 2);
		}
		break;
	}
	case BG_MODE_CENTER:
		cairo_set_source_surface(cr, image,
				(double)width / 2 - img_w / 2,
				(double)height / 2 - img_h / 2);
		break;
	case BG_MODE_TILE: {
		cairo_pattern_t *pattern = cairo_pattern_create_for_surface(image);
		cairo_pattern_set_extend(pattern, CAIRO_EXTEND_REPEAT);
		cairo_set_source(cr, pattern);
		cairo_pattern_destroy(pattern);
		break;
	}
	case BG_MODE_INVALID:
	default:
		cairo_scale(cr, (double)width / img_w, (double)height / img_h);
		cairo_set_source_surface(cr, image, 0, 0);
		break;
	}

	if (alpha >= 1.0) {
		cairo_paint(cr);
	} else {
		cairo_paint_with_alpha(cr, alpha);
	}
	cairo_restore(cr);
}

void musebg_rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
	if (w <= 0 || h <= 0) {
		return;
	}
	double max_r = (w < h ? w : h) / 2.0;
	if (r > max_r) {
		r = max_r;
	}
	if (r <= 0.0) {
		cairo_rectangle(cr, x, y, w, h);
		return;
	}
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

PangoLayout *musebg_text_layout(cairo_t *cr, const char *font, double font_size) {
	PangoLayout *layout = pango_cairo_create_layout(cr);
	PangoFontDescription *desc =
		pango_font_description_from_string(font && *font ? font : "sans");
	/* font_size is in logical pixels; Pango uses points (96 dpi -> 72/96). */
	pango_font_description_set_size(desc,
			(int)lround(font_size * 0.75 * PANGO_SCALE));
	pango_layout_set_font_description(layout, desc);
	pango_font_description_free(desc);
	return layout;
}

void musebg_text_measure(PangoLayout *layout, const char *text, double *w, double *h) {
	pango_layout_set_text(layout, text ? text : "", -1);
	int pw = 0, ph = 0;
	pango_layout_get_size(layout, &pw, &ph);
	if (w) {
		*w = (double)pw / PANGO_SCALE;
	}
	if (h) {
		*h = (double)ph / PANGO_SCALE;
	}
}

PangoLayout *musebg_text_layout_fit(cairo_t *cr, const char *text, const char *font,
		double font_size, double max_width) {
	PangoLayout *layout = musebg_text_layout(cr, font, font_size);
	double w = 0;
	musebg_text_measure(layout, text, &w, NULL);
	if (max_width > 0 && w > max_width && w > 0) {
		g_object_unref(layout);
		double scaled = font_size * max_width / w;
		layout = musebg_text_layout(cr, font, scaled);
	}
	return layout;
}

void musebg_text_draw(cairo_t *cr, PangoLayout *layout, double x, double y, uint32_t rgba) {
	cairo_set_source_u32(cr, rgba);
	cairo_move_to(cr, x, y);
	pango_cairo_show_layout(cr, layout);
}

void musebg_text_draw_box(cairo_t *cr, const char *text, const char *font, double font_size,
		uint32_t rgba, double x, double y, double box_w, double box_h,
		enum text_align halign, enum text_valign valign) {
	PangoLayout *layout = musebg_text_layout(cr, font, font_size);
	double w = 0, h = 0;
	musebg_text_measure(layout, text, &w, &h);

	double tx = x;
	switch (halign) {
	case TEXT_ALIGN_LEFT:
		tx = x;
		break;
	case TEXT_ALIGN_RIGHT:
		tx = x + box_w - w;
		break;
	case TEXT_ALIGN_CENTER:
	default:
		tx = x + (box_w - w) / 2.0;
		break;
	}

	double ty = y;
	switch (valign) {
	case TEXT_VALIGN_TOP:
		ty = y;
		break;
	case TEXT_VALIGN_BOTTOM:
		ty = y + box_h - h;
		break;
	case TEXT_VALIGN_MIDDLE:
	default:
		ty = y + (box_h - h) / 2.0;
		break;
	}

	musebg_text_draw(cr, layout, tx, ty, rgba);
	g_object_unref(layout);
}

int64_t musebg_ms_until_next_second(void) {
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	int64_t remain_ns = (int64_t)1000000000 - ts.tv_nsec;
	int64_t ms = (remain_ns + 999999) / 1000000;
	return ms < 1 ? 1 : ms;
}

int64_t musebg_ms_until_next_minute(void) {
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	struct tm tm;
	localtime_r(&ts.tv_sec, &tm);
	int64_t remain_ns = (int64_t)(60 - tm.tm_sec) * 1000000000 - ts.tv_nsec;
	int64_t ms = (remain_ns + 999999) / 1000000;
	return ms < 1 ? 1 : ms;
}

int64_t musebg_ms_until_next_midnight(void) {
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	struct tm tm;
	localtime_r(&ts.tv_sec, &tm);
	tm.tm_mday += 1;
	tm.tm_hour = 0;
	tm.tm_min = 0;
	tm.tm_sec = 0;
	tm.tm_isdst = -1;
	time_t next = mktime(&tm);
	if (next == (time_t)-1) {
		return 60000;
	}
	int64_t remain_ns = (int64_t)(next - ts.tv_sec) * 1000000000 - ts.tv_nsec;
	if (remain_ns < 1000000) {
		remain_ns = 1000000;
	}
	int64_t ms = (remain_ns + 999999) / 1000000;
	return ms < 1 ? 1 : ms;
}
