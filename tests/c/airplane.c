/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Airplane: the window is itself at the start and gone at the end, it never
 * tears along the folds, folding in half makes it a dart, flying takes it away,
 * and the cells come back to front on the window only.
 */

#include <math.h>

#include <glib.h>

#include "polo-fx.h"

static PoloFxAirplane
plane(double progress, gboolean opening)
{
	return (PoloFxAirplane){ .progress = progress,
				 .opening = opening,
				 .origin = { 200, 150 },
				 .size = { 600, 400 },
				 .screen_size = { 1920, 1080 },
				 .target = { 960, 1000 },
				 .path_length = 1 };
}

static void
test_start(void)
{
	PoloFxAirplane a = plane(0, FALSE);

	for (int i = 0; i <= 10; i++) {
		for (int j = 0; j <= 10; j++) {
			PoloFxVec2 p;
			double depth;

			g_assert_true(polo_fx_airplane_point(
				&a, (PoloFxVec2){ 60.0 * i, 40.0 * j }, &p,
				&depth));
			g_assert_cmpfloat_with_epsilon(p.x, 200 + 60.0 * i,
						       1e-6);
			g_assert_cmpfloat_with_epsilon(p.y, 150 + 40.0 * j,
						       1e-6);
			g_assert_cmpfloat_with_epsilon(depth, 0, 1e-9);
		}
	}
	g_assert_cmpfloat(polo_fx_airplane_opacity(&a), ==, 1.0);
}

static void
test_fades_out(void)
{
	PoloFxAirplane a = plane(0.69, FALSE);

	g_assert_cmpfloat(polo_fx_airplane_opacity(&a), ==, 1.0);
	a.progress = 0.85;
	g_assert_cmpfloat_with_epsilon(polo_fx_airplane_opacity(&a), 0.5, 1e-9);
	a.progress = 1;
	g_assert_cmpfloat(polo_fx_airplane_opacity(&a), ==, 0.0);
}

static void
test_no_tears(void)
{
	for (int opening = 0; opening < 2; opening++) {
		for (int step = 0; step <= 50; step++) {
			PoloFxAirplane a = plane(step / 50.0, opening);
			for (double x = 0; x <= 600; x += 4) {
				for (double y = 0; y <= 400; y += 4) {
					PoloFxVec2 p, q, r;
					double d;

					polo_fx_airplane_point(
						&a, (PoloFxVec2){ x, y }, &p,
						&d);
					polo_fx_airplane_point(
						&a, (PoloFxVec2){ x + 0.5, y },
						&q, &d);
					polo_fx_airplane_point(
						&a, (PoloFxVec2){ x, y + 0.5 },
						&r, &d);
					double gap = fmax(
						hypot(q.x - p.x, q.y - p.y),
						hypot(r.x - p.x, r.y - p.y));

					if (gap > 2)
						g_error("tear at %.1f,%.1f, "
							"progress %.2f: %.2f",
							x, y, a.progress, gap);
				}
			}
		}
	}
}

static void
bounds(const PoloFxAirplane *a, double *w, double *h, double *cx, double *cy)
{
	double x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;

	for (int i = 0; i <= 60; i++) {
		for (int j = 0; j <= 40; j++) {
			PoloFxVec2 p;
			double d;

			polo_fx_airplane_point(
				a, (PoloFxVec2){ 10.0 * i, 10.0 * j }, &p, &d);
			x0 = fmin(x0, p.x);
			y0 = fmin(y0, p.y);
			x1 = fmax(x1, p.x);
			y1 = fmax(y1, p.y);
		}
	}
	*w = x1 - x0;
	*h = y1 - y0;
	*cx = (x0 + x1) / 2;
	*cy = (y0 + y1) / 2;
}

static void
test_folds_then_flies(void)
{
	PoloFxAirplane folded = plane(0.38, FALSE);
	PoloFxAirplane flown = plane(0.99, FALSE);
	double w, h, cx, cy;

	bounds(&folded, &w, &h, &cx, &cy);
	g_assert_cmpfloat(h, <, 400 * 0.25);
	g_assert_cmpfloat(fabs(cx - 500), <, 400);
	bounds(&flown, &w, &h, &cx, &cy);
	g_assert_cmpfloat(w, <, 600 * 0.5);
	g_assert_cmpfloat(hypot(cx - 500, cy - 350), >, 200);
}

static void
test_cells_back_to_front(void)
{
	for (int step = 0; step <= 20; step++) {
		PoloFxAirplane a = plane(step / 20.0, FALSE);
		double x = 180, y = 120, width = 640, height = 460;
		guint cols, rows;

		polo_fx_airplane_grid_size(&a, x, y, width, height, &cols,
					   &rows);
		g_assert_cmpuint(cols * rows, <=, POLO_FX_GRID_MAX_VERTICES);
		PoloFxGrid *grid = polo_fx_grid_new(cols, rows);
		guint32 *order = g_new(guint32, (cols - 1) * (rows - 1));
		guint n = polo_fx_airplane_fill_grid(&a, x, y, width, height,
						     grid, order);

		g_assert_cmpuint(n, >, 0);
		g_assert_cmpuint(n, <, (cols - 1) * (rows - 1));
		double last = -INFINITY;

		for (guint i = 0; i < n; i++) {
			guint c = order[i] % (cols - 1),
			      r = order[i] / (cols - 1);
			const float *a0 = grid->vertices + (r * cols + c) * 4;
			const float *a1 =
				grid->vertices + ((r + 1) * cols + c + 1) * 4;
			double u = (a0[2] + a1[2]) / 2 * width + x;
			double v = (a0[3] + a1[3]) / 2 * height + y;
			PoloFxVec2 p;
			double depth;

			g_assert_true(u > 200 && u < 800 && v > 150 && v < 550);
			polo_fx_airplane_point(&a,
					       (PoloFxVec2){ u - 200, v - 150 },
					       &p, &depth);
			g_assert_cmpfloat(depth, >=, last - 40);
			last = fmax(last, depth);
		}
		g_free(order);
		polo_fx_grid_free(grid);
	}
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/airplane/start", test_start);
	g_test_add_func("/airplane/fades-out", test_fades_out);
	g_test_add_func("/airplane/no-tears", test_no_tears);
	g_test_add_func("/airplane/folds-then-flies", test_folds_then_flies);
	g_test_add_func("/airplane/cells-back-to-front",
			test_cells_back_to_front);
	return g_test_run();
}
