/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The port of Marco's theme parser: every installed theme loads and gives a
 * frame geometry, colours parse as gdk_rgba_parse () parses them, position
 * expressions evaluate, a broken theme is an error, and a translucent tint
 * over the whole frame draws its colour without costing the whole frame on
 * every piece, and a stretched image drawn again from its cache matches the
 * first drawing.
 */

#include <glib/gstdio.h>
#include <pango/pangocairo.h>
#include <string.h>

#include "theme-parser.h"

static void
rgba(void)
{
	PoloRGBA c;

	g_assert_true(polo_marco_rgba_parse(&c, "#ff0000"));
	g_assert_cmpfloat(c.red, ==, 1);
	g_assert_cmpfloat(c.green, ==, 0);
	g_assert_cmpfloat(c.alpha, ==, 1);
	g_assert_true(polo_marco_rgba_parse(&c, "#fff"));
	g_assert_cmpfloat(c.blue, ==, 1);
	g_assert_true(polo_marco_rgba_parse(&c, "white"));
	g_assert_true(polo_marco_rgba_parse(&c, "rgb(255, 0, 51)"));
	g_assert_cmpfloat_with_epsilon(c.blue, 0.2, 1e-9);
	g_assert_true(polo_marco_rgba_parse(&c, "rgba(0,0,0,0.5)"));
	g_assert_cmpfloat(c.alpha, ==, 0.5);
	g_assert_true(polo_marco_rgba_parse(&c, "rgb(50%,0,0)"));
	g_assert_cmpfloat(c.red, ==, 0.5);
	g_assert_false(polo_marco_rgba_parse(&c, "rgb(1,2)"));
	g_assert_false(polo_marco_rgba_parse(&c, "rgba(1,2,3)"));
	g_assert_false(polo_marco_rgba_parse(&c, "notacolour"));
	g_assert_false(polo_marco_rgba_parse(&c, "rgb(1,2,3) x"));
	g_assert_false(polo_marco_rgba_parse(&c, "rgba(0,0,0 0.5)"));
	g_assert_true(polo_marco_rgba_parse(&c, "#0000ff"));
	g_assert_cmpfloat(c.red, ==, 0);
	g_assert_cmpfloat(c.blue, ==, 1);
}

static void
colour_specs(void)
{
	GError *error = NULL;
	PoloColorSpec *spec =
		polo_marco_color_spec_new_from_string("#00ff00", &error);

	g_assert_no_error(error);
	g_assert_nonnull(spec);
	g_assert_cmpint(spec->type, ==, POLO_COLOR_SPEC_BASIC);
	g_assert_cmpfloat(spec->data.basic.color.green, ==, 1);
	polo_marco_color_spec_free(spec);
	g_assert_null(
		polo_marco_color_spec_new_from_string("notacolour", &error));
	g_assert_error(error, POLO_THEME_ERROR, POLO_THEME_ERROR_FAILED);
	g_clear_error(&error);
	spec = polo_marco_color_spec_new_from_string(
		"blend/#000000/#ffffff/0.5", &error);
	g_assert_no_error(error);
	g_assert_cmpint(spec->type, ==, POLO_COLOR_SPEC_BLEND);
	polo_marco_color_spec_free(spec);
}

static int
evaluate(PoloTheme *theme, const char *expression, int *value)
{
	GError *error = NULL;
	PoloDrawSpec *spec =
		polo_marco_draw_spec_new(theme, expression, &error);
	PoloPositionExprEnv env = { 0 };
	int x = 0, y = 0;
	gboolean ok;

	if (!spec) {
		g_clear_error(&error);
		return FALSE;
	}
	env.rect = (PoloRect){ 10, 20, 100, 50 };
	env.object_width = 16;
	env.object_height = 8;
	env.title_width = 60;
	env.theme = theme;
	ok = polo_marco_parse_position_expression(spec, &env, &x, &y, &error);
	g_clear_error(&error);
	polo_marco_draw_spec_free(spec);
	*value = x;
	return ok;
}

static void
expressions(void)
{
	PoloTheme *theme = polo_marco_theme_new();
	GError *error = NULL;
	int value;

	g_assert_true(
		polo_marco_theme_define_int_constant(theme, "Gap", 3, &error));
	g_assert_true(evaluate(theme, "0", &value));
	g_assert_cmpint(value, ==, 10);
	g_assert_true(evaluate(theme, "width - 2", &value));
	g_assert_cmpint(value, ==, 10 + 98);
	g_assert_true(evaluate(theme, "(width - object_width) / 2", &value));
	g_assert_cmpint(value, ==, 10 + 42);
	g_assert_true(evaluate(theme, "2 * 3 + 4", &value));
	g_assert_cmpint(value, ==, 10 + 10);
	g_assert_true(evaluate(theme, "width `max` 200", &value));
	g_assert_cmpint(value, ==, 10 + 200);
	g_assert_true(evaluate(theme, "title_width `min` Gap", &value));
	g_assert_cmpint(value, ==, 10 + 3);
	g_assert_true(evaluate(theme, "7 % 4", &value));
	g_assert_cmpint(value, ==, 10 + 3);
	g_assert_false(evaluate(theme, "width +", &value));
	g_assert_false(evaluate(theme, "nosuchvariable", &value));
	g_assert_false(evaluate(theme, "(1", &value));
	polo_marco_theme_free(theme);
}

typedef struct {
	char *name;
	char *dir;
} ThemeCase;

static void
loads(gconstpointer data)
{
	const ThemeCase *c = data;
	GError *error = NULL;
	PoloTheme *theme = polo_marco_theme_load(c->name, &error);
	PoloButtonLayout layout;
	PoloFrameGeometry geometry;
	PoloThemeBorders borders;

	g_assert_no_error(error);
	g_assert_nonnull(theme);
	polo_marco_parse_button_layout("menu:minimize,maximize,close", FALSE,
				       &layout);
	for (int type = 0; type < POLO_FRAME_TYPE_LAST; type++) {
		if (!polo_marco_theme_get_frame_style(theme, type,
						      POLO_FRAME_HAS_FOCUS))
			continue;
		polo_marco_theme_get_frame_borders(
			theme, type, 14, POLO_FRAME_HAS_FOCUS, &borders);
		polo_marco_theme_calc_geometry(
			theme, type, 14,
			POLO_FRAME_HAS_FOCUS | POLO_FRAME_ALLOWS_DELETE |
				POLO_FRAME_ALLOWS_MINIMIZE |
				POLO_FRAME_ALLOWS_MAXIMIZE |
				POLO_FRAME_ALLOWS_MENU,
			640, 480, &layout, &geometry);
		g_assert_cmpint(geometry.width, ==,
				640 + geometry.borders.total.left +
					geometry.borders.total.right);
		g_assert_cmpint(borders.visible.top, >=, 0);
	}
	polo_marco_theme_free(theme);
}

static PoloThemeColors *
grey_colours(void)
{
	PoloThemeColors *colors = polo_marco_theme_colors_new();
	float values[POLO_THEME_COLOR_COMPONENTS * POLO_THEME_COLOR_STATES * 4];

	for (int i = 0;
	     i < POLO_THEME_COLOR_COMPONENTS * POLO_THEME_COLOR_STATES; i++) {
		float v = (float)(i % 7) / 6;

		values[i * 4] = v;
		values[i * 4 + 1] = v;
		values[i * 4 + 2] = 1 - v;
		values[i * 4 + 3] = 1;
	}
	g_assert_true(polo_marco_theme_colors_set_table(colors, values,
							G_N_ELEMENTS(values)));
	return colors;
}

/* Draws one frame and returns the number of painted titlebar pixels. */
static int
draw(PoloTheme *theme, PoloThemeColors *colors, const char *name,
     PoloFrameType type, PoloFrameFlags flags)
{
	PoloButtonLayout layout;
	PoloFrameGeometry geometry;
	PoloButtonState states[POLO_BUTTON_TYPE_LAST] = { 0 };
	cairo_surface_t *surface;
	cairo_t *cr;
	PangoLayout *title;
	PangoRectangle extents;
	const char *dir = g_getenv("POLO_THEME_PNG_DIR");
	int painted = 0;

	polo_marco_parse_button_layout("menu:minimize,maximize,close", FALSE,
				       &layout);
	surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cr = cairo_create(surface);
	title = pango_cairo_create_layout(cr);
	pango_layout_set_text(title, "A window title", -1);
	pango_layout_get_pixel_extents(title, NULL, &extents);
	cairo_destroy(cr);
	cairo_surface_destroy(surface);

	polo_marco_theme_calc_geometry(theme, type, extents.height, flags, 320,
				       200, &layout, &geometry);
	surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
					     geometry.width, geometry.height);
	cr = cairo_create(surface);
	polo_marco_theme_draw_frame(theme, colors, cr, type, flags, 320, 200,
				    title, extents.height, &layout, states,
				    NULL, NULL);
	g_assert_cmpint(cairo_status(cr), ==, CAIRO_STATUS_SUCCESS);
	cairo_surface_flush(surface);
	{
		const guint32 *data =
			(const guint32 *)cairo_image_surface_get_data(surface);
		int stride = cairo_image_surface_get_stride(surface) / 4;
		int top = geometry.borders.total.top;

		for (int y = geometry.borders.invisible.top; y < top; y++)
			for (int x = 0; x < geometry.width; x++)
				if (data[y * stride + x] >> 24)
					painted++;
	}
	if (dir) {
		char *file = g_strdup_printf(
			"%s/%s-%d-%s.png", dir, name, type,
			flags & POLO_FRAME_HAS_FOCUS ? "focused" : "unfocused");

		cairo_surface_write_to_png(surface, file);
		g_free(file);
	}
	g_object_unref(title);
	cairo_destroy(cr);
	cairo_surface_destroy(surface);
	return painted;
}

static void
draws(gconstpointer data)
{
	const ThemeCase *c = data;
	GError *error = NULL;
	PoloTheme *theme = polo_marco_theme_load(c->name, &error);

	g_assert_no_error(error);
	PoloThemeColors *colors = grey_colours();
	PoloFrameFlags allowed = POLO_FRAME_ALLOWS_DELETE |
		POLO_FRAME_ALLOWS_MINIMIZE | POLO_FRAME_ALLOWS_MAXIMIZE |
		POLO_FRAME_ALLOWS_MENU | POLO_FRAME_ALLOWS_MOVE;

	g_assert_nonnull(theme);
	for (int type = 0; type < POLO_FRAME_TYPE_LAST; type++) {
		if (!polo_marco_theme_get_frame_style(theme, type,
						      POLO_FRAME_HAS_FOCUS))
			continue;
		draw(theme, colors, c->name, type,
		     allowed | POLO_FRAME_HAS_FOCUS);
		draw(theme, colors, c->name, type, allowed);
	}
	g_assert_cmpint(draw(theme, colors, c->name, POLO_FRAME_TYPE_NORMAL,
			     allowed | POLO_FRAME_HAS_FOCUS),
			>, 0);
	polo_marco_theme_colors_free(colors);
	polo_marco_theme_free(theme);
}

static void
custom_colours(void)
{
	PoloThemeColors *colors = polo_marco_theme_colors_new();
	PoloRGBA red = { 1, 0, 0, 1 }, got;
	PoloColorSpec *spec = polo_marco_color_spec_new_from_string(
		"gtk:custom(wm_title,#00ff00)", NULL);

	g_assert_nonnull(spec);
	polo_marco_color_spec_render(spec, colors, &got);
	g_assert_cmpfloat(got.green, ==, 1);
	polo_marco_theme_colors_set_custom(colors, "wm_title", &red);
	polo_marco_color_spec_render(spec, colors, &got);
	g_assert_cmpfloat(got.red, ==, 1);
	g_assert_cmpfloat(got.green, ==, 0);
	polo_marco_theme_colors_set_custom(colors, "wm_title", NULL);
	polo_marco_color_spec_render(spec, colors, &got);
	g_assert_cmpfloat(got.green, ==, 1);
	polo_marco_color_spec_free(spec);
	polo_marco_theme_colors_free(colors);
}

static void
custom_colour_names(void)
{
	PoloTheme *theme;
	const char **names;
	gboolean found = FALSE;

	if (!g_file_test("/usr/share/themes/Menta/metacity-1",
			 G_FILE_TEST_IS_DIR)) {
		g_test_skip("Menta is not installed");
		return;
	}
	theme = polo_marco_theme_load("Menta", NULL);
	g_assert_nonnull(theme);
	names = polo_marco_theme_get_custom_color_names(theme);
	for (int i = 0; names[i]; i++)
		if (strcmp(names[i], "wm_bg_a") == 0)
			found = TRUE;
	g_assert_true(found);
	g_free(names);
	polo_marco_theme_free(theme);
}

static void
broken(void)
{
	char *home = g_dir_make_tmp("polo-theme-XXXXXX", NULL);
	char *dir =
		g_build_filename(home, ".themes", "Broken", "metacity-1", NULL);
	char *file = g_build_filename(dir, "metacity-theme-1.xml", NULL);
	const char *old_home = g_getenv("HOME");
	char *saved = g_strdup(old_home);
	GError *error = NULL;

	g_mkdir_with_parents(dir, 0700);
	g_file_set_contents(file, "<metacity_theme><info><name>x</name>", -1,
			    NULL);
	g_setenv("HOME", home, TRUE);
	g_assert_null(polo_marco_theme_load("Broken", &error));
	g_assert_nonnull(error);
	g_clear_error(&error);
	g_assert_null(polo_marco_theme_load("NoSuchTheme", &error));
	g_assert_error(error, POLO_THEME_ERROR, POLO_THEME_ERROR_FAILED);
	g_clear_error(&error);
	if (saved)
		g_setenv("HOME", saved, TRUE);
	g_unlink(file);
	g_rmdir(dir);
	g_free(file);
	g_free(dir);
	dir = g_build_filename(home, ".themes", "Broken", NULL);
	g_rmdir(dir);
	g_free(dir);
	dir = g_build_filename(home, ".themes", NULL);
	g_rmdir(dir);
	g_free(dir);
	g_rmdir(home);
	g_free(home);
	g_free(saved);
}

static const char tint_theme[] =
	"<?xml version=\"1.0\"?>\n"
	"<metacity_theme>\n"
	"<info><name>TintTest</name><author>x</author><copyright>x</"
	"copyright><date>x</date><description>x</description></info>\n"
	"<frame_geometry name=\"g\">\n"
	"<distance name=\"left_width\" value=\"4\"/>\n"
	"<distance name=\"right_width\" value=\"4\"/>\n"
	"<distance name=\"bottom_height\" value=\"4\"/>\n"
	"<distance name=\"left_titlebar_edge\" value=\"0\"/>\n"
	"<distance name=\"right_titlebar_edge\" value=\"0\"/>\n"
	"<distance name=\"title_vertical_pad\" value=\"0\"/>\n"
	"<aspect_ratio name=\"button\" value=\"1.0\"/>\n"
	"<border name=\"title_border\" left=\"0\" right=\"0\" top=\"2\" "
	"bottom=\"2\"/>\n"
	"<border name=\"button_border\" left=\"0\" right=\"0\" top=\"0\" "
	"bottom=\"0\"/>\n"
	"</frame_geometry>\n"
	"<draw_ops name=\"nothing\"/>\n"
	"<draw_ops name=\"stretched\">\n"
	"<image filename=\"ramp.png\" x=\"0\" y=\"0\" width=\"width\" "
	"height=\"height\"/>\n"
	"</draw_ops>\n"
	"<draw_ops name=\"tint\">\n"
	"<tint color=\"#204080\" alpha=\"0.33\" x=\"0\" y=\"0\" "
	"width=\"width\" height=\"height\"/>\n"
	"</draw_ops>\n"
	"<frame_style name=\"s\" geometry=\"g\">\n"
	"<piece position=\"entire_background\" draw_ops=\"tint\"/>\n"
	"<piece position=\"titlebar\" draw_ops=\"stretched\"/>\n"
	"<button function=\"close\" state=\"normal\" draw_ops=\"nothing\"/>\n"
	"<button function=\"close\" state=\"pressed\" draw_ops=\"nothing\"/>\n"
	"<button function=\"maximize\" state=\"normal\" "
	"draw_ops=\"nothing\"/>\n"
	"<button function=\"maximize\" state=\"pressed\" "
	"draw_ops=\"nothing\"/>\n"
	"<button function=\"minimize\" state=\"normal\" "
	"draw_ops=\"nothing\"/>\n"
	"<button function=\"minimize\" state=\"pressed\" "
	"draw_ops=\"nothing\"/>\n"
	"<button function=\"menu\" state=\"normal\" draw_ops=\"nothing\"/>\n"
	"<button function=\"menu\" state=\"pressed\" draw_ops=\"nothing\"/>\n"
	"<button function=\"left_left_background\" state=\"normal\" "
	"draw_ops=\"nothing\"/>\n"
	"<button function=\"left_left_background\" state=\"pressed\" "
	"draw_ops=\"nothing\"/>\n"
	"<button function=\"left_middle_background\" state=\"normal\" "
	"draw_ops=\"nothing\"/>\n"
	"<button function=\"left_middle_background\" state=\"pressed\" "
	"draw_ops=\"nothing\"/>\n"
	"<button function=\"left_right_background\" state=\"normal\" "
	"draw_ops=\"nothing\"/>\n"
	"<button function=\"left_right_background\" state=\"pressed\" "
	"draw_ops=\"nothing\"/>\n"
	"<button function=\"right_left_background\" state=\"normal\" "
	"draw_ops=\"nothing\"/>\n"
	"<button function=\"right_left_background\" state=\"pressed\" "
	"draw_ops=\"nothing\"/>\n"
	"<button function=\"right_middle_background\" state=\"normal\" "
	"draw_ops=\"nothing\"/>\n"
	"<button function=\"right_middle_background\" state=\"pressed\" "
	"draw_ops=\"nothing\"/>\n"
	"<button function=\"right_right_background\" state=\"normal\" "
	"draw_ops=\"nothing\"/>\n"
	"<button function=\"right_right_background\" state=\"pressed\" "
	"draw_ops=\"nothing\"/>\n"
	"</frame_style>\n"
	"<frame_style_set name=\"set\">\n"
	"<frame focus=\"yes\" state=\"normal\" resize=\"both\" style=\"s\"/>\n"
	"<frame focus=\"no\" state=\"normal\" resize=\"both\" style=\"s\"/>\n"
	"<frame focus=\"yes\" state=\"maximized\" style=\"s\"/>\n"
	"<frame focus=\"no\" state=\"maximized\" style=\"s\"/>\n"
	"<frame focus=\"yes\" state=\"shaded\" style=\"s\"/>\n"
	"<frame focus=\"no\" state=\"shaded\" style=\"s\"/>\n"
	"<frame focus=\"yes\" state=\"maximized_and_shaded\" style=\"s\"/>\n"
	"<frame focus=\"no\" state=\"maximized_and_shaded\" style=\"s\"/>\n"
	"</frame_style_set>\n"
	"<window type=\"normal\" style_set=\"set\"/>\n"
	"<window type=\"dialog\" style_set=\"set\"/>\n"
	"<window type=\"modal_dialog\" style_set=\"set\"/>\n"
	"<window type=\"menu\" style_set=\"set\"/>\n"
	"<window type=\"utility\" style_set=\"set\"/>\n"
	"<window type=\"border\" style_set=\"set\"/>\n"
	"</metacity_theme>\n";

static PoloTheme *tint_fixture;

static char *data_home;

static PoloTheme *
load_tint_theme(void)
{
	if (tint_fixture)
		return tint_fixture;

	char *dir = g_build_filename(data_home, "themes", "TintTest",
				     "metacity-1", NULL);
	char *file = g_build_filename(dir, "metacity-theme-1.xml", NULL);
	char *ramp = g_build_filename(dir, "ramp.png", NULL);
	cairo_surface_t *image =
		cairo_image_surface_create(CAIRO_FORMAT_RGB24, 16, 4);
	cairo_t *cr = cairo_create(image);
	cairo_pattern_t *gradient = cairo_pattern_create_linear(0, 0, 16, 0);
	GError *error = NULL;

	cairo_pattern_add_color_stop_rgb(gradient, 0, 1, 0, 0);
	cairo_pattern_add_color_stop_rgb(gradient, 1, 0, 0, 1);
	cairo_set_source(cr, gradient);
	cairo_paint(cr);
	cairo_pattern_destroy(gradient);
	cairo_destroy(cr);
	g_mkdir_with_parents(dir, 0700);
	cairo_surface_write_to_png(image, ramp);
	cairo_surface_destroy(image);
	g_file_set_contents(file, tint_theme, -1, NULL);
	tint_fixture = polo_marco_theme_load("TintTest", &error);
	g_assert_no_error(error);
	g_free(ramp);
	g_free(file);
	g_free(dir);
	return tint_fixture;
}

static void
remove_tree(const char *path)
{
	GDir *dir = g_dir_open(path, 0, NULL);
	const char *name;

	while (dir && (name = g_dir_read_name(dir))) {
		char *child = g_build_filename(path, name, NULL);

		if (g_file_test(child, G_FILE_TEST_IS_DIR))
			remove_tree(child);
		else
			g_unlink(child);
		g_free(child);
	}
	if (dir)
		g_dir_close(dir);
	g_rmdir(path);
}

static double
render_left_edge(PoloTheme *theme, PoloThemeColors *colors, int width,
		 int height, guint32 *pixel)
{
	PoloFrameFlags flags = POLO_FRAME_ALLOWS_DELETE | POLO_FRAME_HAS_FOCUS;
	PoloButtonState states[POLO_BUTTON_TYPE_LAST] = { 0 };
	PoloButtonLayout layout;
	PoloFrameGeometry geometry;
	double best = G_MAXDOUBLE;
	int text_height;

	polo_marco_parse_button_layout("menu:close", FALSE, &layout);
	text_height = polo_marco_frame_text_height(
		theme, POLO_FRAME_TYPE_NORMAL, flags, "Sans 10", NULL, 96);
	polo_marco_theme_calc_geometry(theme, POLO_FRAME_TYPE_NORMAL,
				       text_height, flags, width, height,
				       &layout, &geometry);

	int top = geometry.borders.total.top;
	int left = geometry.borders.total.left;
	int middle = geometry.height - top - geometry.borders.total.bottom;
	guint32 *pixels = g_new0(guint32, left * middle);

	for (int i = 0; i < 5; i++) {
		gint64 start = g_get_monotonic_time();

		polo_marco_frame_render(theme, colors, POLO_FRAME_TYPE_NORMAL,
					flags, width, height, "Title",
					"Sans 10", NULL, 96, &layout, states, 0,
					top, (guint8 *)pixels, left, middle,
					left * 4, 1, NULL, NULL);
		best = MIN(best, (g_get_monotonic_time() - start) / 1000.0);
	}
	*pixel = pixels[(middle / 2) * left + left / 2];
	g_free(pixels);
	return best;
}

static void
assert_channel(guint32 pixel, int shift, int expected)
{
	int got = (pixel >> shift) & 0xff;

	g_assert_cmpint(ABS(got - expected), <=, 1);
}

static void
tint_alpha(void)
{
	PoloTheme *theme = load_tint_theme();
	PoloThemeColors *colors = polo_marco_theme_colors_new();
	guint32 pixel;

	render_left_edge(theme, colors, 400, 300, &pixel);
	assert_channel(pixel, 24, 84);
	assert_channel(pixel, 16, 0x20 * 84 / 255);
	assert_channel(pixel, 8, 0x40 * 84 / 255);
	assert_channel(pixel, 0, 0x80 * 84 / 255);
	polo_marco_theme_colors_free(colors);
}

static void
tint_cost(void)
{
	PoloTheme *theme = load_tint_theme();
	PoloThemeColors *colors = polo_marco_theme_colors_new();
	guint32 pixel;
	double small = render_left_edge(theme, colors, 400, 300, &pixel);
	double large = render_left_edge(theme, colors, 3840, 2100, &pixel);

	g_test_message("left edge %.2f ms at 400x300, %.2f ms at 3840x2100",
		       small, large);
	g_assert_cmpfloat(large, <, small * 6 + 2);
	polo_marco_theme_colors_free(colors);
}

static guint32 *
render_top_edge(PoloTheme *theme, PoloThemeColors *colors, int width,
		int *n_pixels, int *frame_width)
{
	PoloFrameFlags flags = POLO_FRAME_ALLOWS_DELETE | POLO_FRAME_HAS_FOCUS;
	PoloButtonState states[POLO_BUTTON_TYPE_LAST] = { 0 };
	PoloButtonLayout layout;
	PoloFrameGeometry geometry;
	int text_height;

	polo_marco_parse_button_layout("menu:close", FALSE, &layout);
	text_height = polo_marco_frame_text_height(
		theme, POLO_FRAME_TYPE_NORMAL, flags, "Sans 10", NULL, 96);
	polo_marco_theme_calc_geometry(theme, POLO_FRAME_TYPE_NORMAL,
				       text_height, flags, width, 300, &layout,
				       &geometry);

	int top = geometry.borders.total.top;
	guint32 *pixels = g_new0(guint32, geometry.width * top);

	polo_marco_frame_render(theme, colors, POLO_FRAME_TYPE_NORMAL, flags,
				width, 300, "", "Sans 10", NULL, 96, &layout,
				states, 0, 0, (guint8 *)pixels, geometry.width,
				top, geometry.width * 4, 1, NULL, NULL);
	*n_pixels = geometry.width * top;
	*frame_width = geometry.width;
	return pixels;
}

static void
image_cache(void)
{
	PoloTheme *theme = load_tint_theme();
	PoloThemeColors *colors = polo_marco_theme_colors_new();
	int n_first, n_wide, n_again, w_first, w_wide, w_again;
	guint32 *first =
		render_top_edge(theme, colors, 400, &n_first, &w_first);
	guint32 *wide = render_top_edge(theme, colors, 600, &n_wide, &w_wide);
	guint32 *again =
		render_top_edge(theme, colors, 400, &n_again, &w_again);
	int row = n_wide / w_wide / 2 * w_wide;

	g_assert_cmpint(n_first, ==, n_again);
	g_assert_cmpmem(first, n_first * 4, again, n_again * 4);
	g_assert_cmpint((wide[row + 2] >> 16) & 0xff, >, 200);
	g_assert_cmpint((wide[row + w_wide - 8] >> 16) & 0xff, <, 40);
	g_assert_cmpint(wide[row + w_wide - 8] & 0xff, >, 200);
	g_free(first);
	g_free(wide);
	g_free(again);
	polo_marco_theme_colors_free(colors);
}

static void
free_case(gpointer data)
{
	ThemeCase *c = data;

	g_free(c->name);
	g_free(c->dir);
	g_free(c);
}

static void
add_installed(void)
{
	const char *const *dirs = g_get_system_data_dirs();
	GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);

	for (int i = 0; dirs[i]; i++) {
		char *themes = g_build_filename(dirs[i], "themes", NULL);
		GDir *dir = g_dir_open(themes, 0, NULL);
		const char *name;

		while (dir && (name = g_dir_read_name(dir))) {
			char *metacity = g_build_filename(themes, name,
							  "metacity-1", NULL);

			if (!g_hash_table_contains(seen, name) &&
			    g_file_test(metacity, G_FILE_TEST_IS_DIR)) {
				ThemeCase *c = g_new0(ThemeCase, 1);
				char *path;

				c->name = g_strdup(name);
				c->dir = metacity;
				g_hash_table_add(seen, c->name);
				path = g_strdup_printf("/theme/loads/%s", name);
				g_test_add_data_func(path, c, loads);
				g_free(path);
				path = g_strdup_printf("/theme/draws/%s", name);
				g_test_add_data_func_full(path, c, draws,
							  free_case);
				g_free(path);
			} else {
				g_free(metacity);
			}
		}
		if (dir)
			g_dir_close(dir);
		g_free(themes);
	}
	g_hash_table_unref(seen);
}

int
main(int argc, char **argv)
{
	data_home = g_dir_make_tmp("polo-theme-XXXXXX", NULL);
	g_setenv("XDG_DATA_HOME", data_home, TRUE);
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/theme/rgba", rgba);
	g_test_add_func("/theme/colour-specs", colour_specs);
	g_test_add_func("/theme/custom-colours", custom_colours);
	g_test_add_func("/theme/custom-colour-names", custom_colour_names);
	g_test_add_func("/theme/expressions", expressions);
	g_test_add_func("/theme/broken", broken);
	g_test_add_func("/theme/tint-alpha", tint_alpha);
	g_test_add_func("/theme/tint-cost", tint_cost);
	g_test_add_func("/theme/image-cache", image_cache);
	int status;

	add_installed();
	status = g_test_run();
	if (tint_fixture)
		polo_marco_theme_free(tint_fixture);
	remove_tree(data_home);
	g_free(data_home);
	pango_cairo_font_map_set_default(NULL);
	return status;
}
