#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "render.h"

static void check_rect(const char *xs, const char *ys, const char *ws, const char *hs,
		int out_w, int out_h, int ex, int ey, int ew, int eh) {
	struct widget_config wc;
	memset(&wc, 0, sizeof(wc));
	wc.name = "test";
	wc.x_spec = (char *)xs;
	wc.y_spec = (char *)ys;
	wc.w_spec = (char *)ws;
	wc.h_spec = (char *)hs;
	int x = -1, y = -1, w = -1, h = -1;
	bool ok = config_resolve_rect(&wc, out_w, out_h, &x, &y, &w, &h);
	if (!ok) {
		fprintf(stderr, "resolve failed for x=%s y=%s w=%s h=%s\n",
				xs ? xs : "(null)", ys ? ys : "(null)", ws ? ws : "(null)",
				hs ? hs : "(null)");
		assert(0);
	}
	if (x != ex || y != ey || w != ew || h != eh) {
		fprintf(stderr, "rect mismatch for x=%s y=%s w=%s h=%s: "
				"got %d,%d,%d,%d expected %d,%d,%d,%d\n",
				xs ? xs : "(null)", ys ? ys : "(null)", ws ? ws : "(null)",
				hs ? hs : "(null)", x, y, w, h, ex, ey, ew, eh);
		assert(0);
	}
}

static void check_rect_invalid(const char *xs, const char *ys, const char *ws,
		const char *hs) {
	struct widget_config wc;
	memset(&wc, 0, sizeof(wc));
	wc.name = "test";
	wc.x_spec = (char *)xs;
	wc.y_spec = (char *)ys;
	wc.w_spec = (char *)ws;
	wc.h_spec = (char *)hs;
	int x, y, w, h;
	assert(!config_resolve_rect(&wc, 1920, 1080, &x, &y, &w, &h));
}

int main(void) {
	/* Colors */
	uint32_t color = 0;
	assert(musebg_parse_color("#89b4fa", &color));
	assert(color == 0x89B4FAFFu);
	assert(musebg_parse_color("89b4fa", &color));
	assert(color == 0x89B4FAFFu);
	assert(musebg_parse_color("#89b4fa80", &color));
	assert(color == 0x89B4FA80u);
	assert(musebg_parse_color("00000000", &color));
	assert(color == 0x00000000u);
	assert(!musebg_parse_color("#fff", &color));
	assert(!musebg_parse_color("zzzzzz", &color));
	assert(!musebg_parse_color(NULL, &color));

	/* Background modes */
	assert(musebg_parse_bg_mode("stretch") == BG_MODE_STRETCH);
	assert(musebg_parse_bg_mode("fill") == BG_MODE_FILL);
	assert(musebg_parse_bg_mode("fit") == BG_MODE_FIT);
	assert(musebg_parse_bg_mode("center") == BG_MODE_CENTER);
	assert(musebg_parse_bg_mode("tile") == BG_MODE_TILE);
	assert(musebg_parse_bg_mode("nope") == BG_MODE_INVALID);
	assert(musebg_parse_bg_mode(NULL) == BG_MODE_INVALID);

	/* Rectangles: pixels and percentages */
	check_rect("0", "0", "100%", "100%", 1920, 1080, 0, 0, 1920, 1080);
	check_rect(NULL, NULL, "50%", "50%", 1920, 1080, 0, 0, 960, 540);
	check_rect("10%", "50%", "50%", "25%", 1920, 1080, 192, 540, 960, 270);
	check_rect("10", "20", "300", "40", 1920, 1080, 10, 20, 300, 40);
	check_rect(" 7% ", " 3% ", "20 %", "10%", 1000, 500, 70, 15, 200, 50);

	/* Negative offsets: gap from the right / bottom edge */
	check_rect("-5%", "-10%", "20%", "15%", 1920, 1080,
			1920 - 384 - 96, 1080 - 162 - 108, 384, 162);
	check_rect("-20", "-30", "100", "50", 1920, 1080,
			1920 - 100 - 20, 1080 - 50 - 30, 100, 50);

	/* Clamping to the output bounds */
	check_rect("95%", "95%", "20%", "20%", 1920, 1080, 1536, 864, 384, 216);
	check_rect("-150%", "-150%", "20%", "20%", 1920, 1080, 0, 0, 384, 216);
	check_rect("0", "0", "200%", "200%", 1920, 1080, 0, 0, 1920, 1080);

	/* Invalid geometries */
	check_rect_invalid("abc", "0", "10%", "10%");
	check_rect_invalid("0", "0", NULL, "10%");
	check_rect_invalid("0", "0", "10%", NULL);
	check_rect_invalid("0", "0", "0%", "10%");
	check_rect_invalid("0", "0", "10%", "-5%");
	check_rect_invalid("0", "0", "10px", "10%");

	/* Widget properties: last value wins */
	struct kv_pair props[] = {
		{"color", "#111111"},
		{"bars", "32"},
		{"color", "#222222"},
	};
	struct widget_config wc;
	memset(&wc, 0, sizeof(wc));
	wc.name = "test";
	wc.props = props;
	wc.n_props = 3;
	assert(strcmp(config_prop(&wc, "color", "fallback"), "#222222") == 0);
	assert(strcmp(config_prop(&wc, "missing", "fallback"), "fallback") == 0);
	assert(config_prop_int(&wc, "bars", 0) == 32);
	assert(config_prop_int(&wc, "missing", 7) == 7);
	assert(config_prop_double(&wc, "missing", 1.5) == 1.5);

	printf("all layout/config tests passed\n");
	return 0;
}
