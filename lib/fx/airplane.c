/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Compiz's Airplane animation (compiz-plugins-extra, animationaddon/
 * airplane3d.c and the parts of polygon.c it draws with): the window folds
 * into a paper airplane in eight pieces and flies off towards the pointer.
 * A point of the window takes the 3D transform of the piece it lies in;
 * every fold line is an edge between the pieces it moves, so the window
 * stays in one piece. Each piece is seen in perspective about its own
 * centre, as Compiz's CorrectPerspectivePolygon draws it.
 *
 * Copyright (C) 2006 Erkin Bahceci
 * Airplane added by Carlo Palma, based on code by Mark J. Kilgard
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <math.h>
#include <stdlib.h>

#include "polo-fx.h"

#define N_PIECES 8
#define Z_CAMERA 0.866025404
#define FADE 0.30

typedef struct {
	double x, y, z;
} Vec3;

typedef struct {
	PoloFxVec2 corners[4];
	Vec3 axis;
	PoloFxVec2 offset;
	double angle;
	double duration;
	Vec3 axis_a;
	double angle_a;
	Vec3 axis_b;
	PoloFxVec2 offset_b;
	double angle_b;
	double duration_b;
} Piece;

typedef struct {
	Piece pieces[N_PIECES];
	double rot[N_PIECES][3];
	Vec3 fly_rotation;
	double fly_scale;
	PoloFxVec2 center;
	PoloFxVec2 center_start;
} State;

static double
clamp01(double x)
{
	return x < 0 ? 0 : x > 1 ? 1 : x;
}

static double
stage(double progress, double start, double duration)
{
	return duration > 0 ? clamp01((progress - start) / duration) : 0;
}

static void
make_pieces(Piece *pieces, double w, double h)
{
	double h2 = h / 2, h3 = h / 3, h4 = h / 4, h6 = h / 6;
	const double right = w - h2;
	const PoloFxVec2 corners[N_PIECES][4] = {
		{ { -h2, 0 }, { -h2, h2 }, { -h3, h2 }, { -h3, h6 } },
		{ { -h3, h6 }, { -h3, h2 }, { 0, h2 }, { 0, h2 } },
		{ { -h3, h6 }, { 0, h2 }, { right, h2 }, { right, h6 } },
		{ { -h2, 0 }, { -h3, h6 }, { right, h6 }, { right, 0 } },
		{ { -h3, -h6 }, { -h2, 0 }, { right, 0 }, { right, -h6 } },
		{ { 0, -h2 }, { -h3, -h6 }, { right, -h6 }, { right, -h2 } },
		{ { -h3, -h2 }, { -h3, -h6 }, { -h3, -h6 }, { 0, -h2 } },
		{ { -h2, -h2 }, { -h2, 0 }, { -h3, -h6 }, { -h3, -h2 } },
	};
	const Vec3 x_axis = { 1, 0, 0 }, none = { 0, 0, 0 };

	for (int i = 0; i < N_PIECES; i++) {
		Piece *p = &pieces[i];
		gboolean lower = i < 4;

		for (int k = 0; k < 4; k++)
			p->corners[k] = corners[i][k];
		p->duration = 0.19;
		p->duration_b = 0.19;
		p->axis_a = x_axis;
		p->angle_a = lower ? 84 : -84;
		p->axis = none;
		p->offset = (PoloFxVec2){ 0, 0 };
		p->angle = 0;
		p->axis_b = none;
		p->offset_b = (PoloFxVec2){ 0, 0 };
		p->angle_b = 0;
		switch (i) {
		case 0:
		case 1:
			p->axis = (Vec3){ 1, 1, 0 };
			p->offset = (PoloFxVec2){ -h4, h4 };
			p->angle = 179.5;
			break;
		case 6:
		case 7:
			p->axis = (Vec3){ 1, -1, 0 };
			p->offset = (PoloFxVec2){ -h4, -h4 };
			p->angle = -179.5;
			break;
		default:
			p->duration = 0;
			break;
		}
		switch (i) {
		case 1:
		case 2:
			p->axis_b = x_axis;
			p->offset_b = (PoloFxVec2){ 0, h6 };
			p->angle_b = -84;
			break;
		case 5:
		case 6:
			p->axis_b = x_axis;
			p->offset_b = (PoloFxVec2){ 0, -h6 };
			p->angle_b = 84;
			break;
		case 3:
		case 4:
			p->duration_b = 0;
			break;
		default:
			break;
		}
	}
}

static double
forward(const PoloFxAirplane *a)
{
	return clamp01(a->progress);
}

static void
compute(const PoloFxAirplane *a, State *s)
{
	double fp = forward(a);
	double w = a->size.x, h = a->size.y;
	double length = a->path_length > 0 ? a->path_length : 1;
	double screen_w = a->screen_size.x > 0 ? a->screen_size.x : w;

	make_pieces(s->pieces, w, h);
	s->center_start =
		(PoloFxVec2){ a->origin.x + h / 2, a->origin.y + h / 2 };
	s->center = s->center_start;
	s->fly_rotation = (Vec3){ 0, 0, 0 };
	s->fly_scale = 0;

	for (int i = 0; i < N_PIECES; i++) {
		const Piece *p = &s->pieces[i];
		double one = fp >= 0.58 ? 1 : stage(fp, 0, p->duration);
		double two = fp >= 0.58 ? 1 : stage(fp, 0.19, 0.19);
		double three = fp >= 0.58 ? 1 : stage(fp, 0.38, p->duration_b);

		if (fp >= 0.58 && p->duration == 0)
			one = 0;
		if (fp >= 0.58 && p->duration_b == 0)
			three = 0;
		s->rot[i][0] = one * p->angle;
		s->rot[i][1] = two * p->angle_a;
		s->rot[i][2] = three * p->angle_b;
	}

	if (fp < 0.58)
		return;

	double four = clamp01((fp - 0.58) / 0.09);
	double five = clamp01((fp - 0.59) / 0.41);
	double theta = five * -G_PI_2 * length;
	double sign = a->opening ? -1 : 1;
	double fly_x = screen_w * 0.4 * sin(2 * theta);
	double to_target =
		(a->target.x -
		 (s->center_start.x +
		  sign * screen_w * 0.4 * sin(2 * -G_PI_2 * length))) *
		five;
	double fly_y = (a->target.y - s->center_start.y) * -sin(theta / length);
	double z =
		((atan(2.0) + G_PI_2) * sin(theta) - G_PI_2) * 180 / G_PI + 90;

	if (a->opening)
		fly_x = -fly_x;
	else
		z = -z;
	s->fly_rotation = (Vec3){ four * 90, four * 10, z };
	s->fly_scale = five * 6 * (w / (screen_w / 2));
	s->center = (PoloFxVec2){ s->center_start.x + fly_x + to_target,
				  s->center_start.y + fly_y };
}

static Vec3
rotate(Vec3 v, Vec3 axis, double degrees)
{
	double len = sqrt(axis.x * axis.x + axis.y * axis.y + axis.z * axis.z);

	if (len == 0 || degrees == 0)
		return v;
	double x = axis.x / len, y = axis.y / len, z = axis.z / len;
	double c = cos(degrees * G_PI / 180), sn = sin(degrees * G_PI / 180);
	double t = 1 - c;

	return (Vec3){
		(t * x * x + c) * v.x + (t * x * y - sn * z) * v.y +
			(t * x * z + sn * y) * v.z,
		(t * x * y + sn * z) * v.x + (t * y * y + c) * v.y +
			(t * y * z - sn * x) * v.z,
		(t * x * z - sn * y) * v.x + (t * y * z + sn * x) * v.y +
			(t * z * z + c) * v.z,
	};
}

static Vec3
rotate_about(Vec3 v, PoloFxVec2 at, Vec3 axis, double degrees)
{
	Vec3 r = rotate((Vec3){ v.x - at.x, v.y - at.y, v.z }, axis, degrees);

	return (Vec3){ r.x + at.x, r.y + at.y, r.z };
}

static double
cross(PoloFxVec2 a, PoloFxVec2 b, PoloFxVec2 p)
{
	return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
}

static gboolean
inside(const Piece *p, PoloFxVec2 point)
{
	const double eps = 1e-6;
	gboolean neg = FALSE, pos = FALSE;

	for (int k = 0; k < 4; k++) {
		PoloFxVec2 a = p->corners[k], b = p->corners[(k + 1) % 4];

		if (fabs(a.x - b.x) < eps && fabs(a.y - b.y) < eps)
			continue;
		double c = cross(a, b, point);

		if (c > eps)
			pos = TRUE;
		else if (c < -eps)
			neg = TRUE;
	}
	return !(pos && neg);
}

static int
piece_at(const State *s, PoloFxVec2 local)
{
	for (int i = 0; i < N_PIECES; i++)
		if (inside(&s->pieces[i], local))
			return i;
	return 3;
}

static void
transform(const PoloFxAirplane *a, const State *s, PoloFxVec2 window,
	  PoloFxVec2 *screen, double *depth)
{
	double h2 = a->size.y / 2;
	double screen_w = a->screen_size.x > 0 ? a->screen_size.x : a->size.x;
	PoloFxVec2 local = { CLAMP(window.x, 0, a->size.x) - h2,
			     CLAMP(window.y, 0, a->size.y) - h2 };
	int i = piece_at(s, local);
	const Piece *p = &s->pieces[i];
	Vec3 v = { local.x, local.y, 0 };
	double scale = 1 / (1 + s->fly_scale);

	v = rotate_about(v, p->offset, p->axis, s->rot[i][0]);
	v = rotate_about(v, p->offset_b, p->axis_b, s->rot[i][2]);
	v = rotate_about(v, (PoloFxVec2){ 0, 0 }, p->axis_a, s->rot[i][1]);
	v = (Vec3){ v.x * scale, v.y * scale, v.z * scale };
	v = rotate(v, (Vec3){ 0, 0, 1 }, s->fly_rotation.z);
	v = rotate(v, (Vec3){ 0, 1, 0 }, -s->fly_rotation.y);
	v = rotate(v, (Vec3){ 1, 0, 0 }, s->fly_rotation.x);

	double f = Z_CAMERA / (Z_CAMERA - v.z / screen_w);

	screen->x = s->center.x + v.x * f;
	screen->y = s->center.y + v.y * f;
	*depth = v.z;
}

gboolean
polo_fx_airplane_point(const PoloFxAirplane *a, PoloFxVec2 window,
		       PoloFxVec2 *screen, double *depth)
{
	State s;
	double z;

	if (a->size.x <= 0 || a->size.y <= 0)
		return FALSE;
	compute(a, &s);
	transform(a, &s, window, screen, depth ? depth : &z);
	return TRUE;
}

double
polo_fx_airplane_opacity(const PoloFxAirplane *a)
{
	double length = a->path_length > 0 ? a->path_length : 1;
	double fade = length >= 1 ? FADE / length : FADE;
	double passed = forward(a) - (1 - fade);

	return passed > 0 ? clamp01(1 - passed / fade) : 1;
}

static guint
lines(double start, double length, const double *extra, int n_extra,
      double step, double *out)
{
	int n = (int)ceil(length / step);
	guint count = 0;

	for (int i = 0; i <= n; i++) {
		double at = i == n ? start + length : start + i * step;

		if (out)
			out[count] = at;
		count++;
	}
	for (int i = 0; i < n_extra; i++) {
		double at = extra[i];
		gboolean near = FALSE;

		if (at <= start || at >= start + length)
			continue;
		for (int j = 0; j <= n && !near; j++) {
			double grid =
				j == n ? start + length : start + j * step;

			near = fabs(grid - at) < 0.5;
		}
		if (near)
			continue;
		if (out)
			out[count] = at;
		count++;
	}
	return count;
}

static int
compare_double(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;

	return x < y ? -1 : x > y ? 1 : 0;
}

static double
step_for(double width, double height)
{
	double step = ceil(sqrt(width * height / 30000.0));

	return step < 8 ? 8 : step;
}

static void
fold_lines(const PoloFxAirplane *a, double xs[4], double ys[5])
{
	double h = a->size.y;

	xs[0] = a->origin.x;
	xs[1] = a->origin.x + h / 6;
	xs[2] = a->origin.x + h / 2;
	xs[3] = a->origin.x + a->size.x;
	ys[0] = a->origin.y;
	ys[1] = a->origin.y + h / 3;
	ys[2] = a->origin.y + h / 2;
	ys[3] = a->origin.y + 2 * h / 3;
	ys[4] = a->origin.y + h;
}

void
polo_fx_airplane_grid_size(const PoloFxAirplane *a, double x, double y,
			   double width, double height, guint *cols,
			   guint *rows)
{
	double xs[4], ys[5];
	double step = step_for(width, height);

	fold_lines(a, xs, ys);
	*cols = lines(x, width, xs, 4, step, NULL);
	*rows = lines(y, height, ys, 5, step, NULL);
}

typedef struct {
	double depth;
	guint32 cell;
} Cell;

static int
compare_cell(const void *a, const void *b)
{
	const Cell *x = a, *y = b;

	if (x->depth != y->depth)
		return x->depth < y->depth ? -1 : 1;
	return x->cell < y->cell ? -1 : x->cell > y->cell ? 1 : 0;
}

guint
polo_fx_airplane_fill_grid(const PoloFxAirplane *a, double x, double y,
			   double width, double height, PoloFxGrid *grid,
			   guint32 *order)
{
	double xs[4], ys[5];
	double step = step_for(width, height);
	guint cols, rows, n_cells = 0;
	State s;

	if (width <= 0 || height <= 0 || a->size.x <= 0 || a->size.y <= 0)
		return 0;
	polo_fx_airplane_grid_size(a, x, y, width, height, &cols, &rows);
	if (grid->cols != cols || grid->rows != rows)
		return 0;
	fold_lines(a, xs, ys);

	double *gx = g_new(double, cols);
	double *gy = g_new(double, rows);
	double *depth = g_new(double, (gsize)cols *rows);
	Cell *cells = g_new(Cell, (gsize)(cols - 1) * (rows - 1));

	lines(x, width, xs, 4, step, gx);
	lines(y, height, ys, 5, step, gy);
	qsort(gx, cols, sizeof *gx, compare_double);
	qsort(gy, rows, sizeof *gy, compare_double);
	compute(a, &s);

	for (guint r = 0; r < rows; r++) {
		for (guint c = 0; c < cols; c++) {
			float *v = grid->vertices + (r * cols + c) * 4;
			PoloFxVec2 screen;

			transform(a, &s,
				  (PoloFxVec2){ gx[c] - a->origin.x,
						gy[r] - a->origin.y },
				  &screen, &depth[r * cols + c]);
			v[0] = (float)screen.x;
			v[1] = (float)screen.y;
			v[2] = (float)((gx[c] - x) / width);
			v[3] = (float)((gy[r] - y) / height);
		}
	}

	for (guint r = 0; r + 1 < rows; r++) {
		for (guint c = 0; c + 1 < cols; c++) {
			double mx = (gx[c] + gx[c + 1]) / 2;
			double my = (gy[r] + gy[r + 1]) / 2;

			if (mx <= a->origin.x ||
			    mx >= a->origin.x + a->size.x ||
			    my <= a->origin.y || my >= a->origin.y + a->size.y)
				continue;
			cells[n_cells++] =
				(Cell){ (depth[r * cols + c] +
					 depth[r * cols + c + 1] +
					 depth[(r + 1) * cols + c] +
					 depth[(r + 1) * cols + c + 1]) /
						4,
					r * (cols - 1) + c };
		}
	}
	qsort(cells, n_cells, sizeof *cells, compare_cell);
	for (guint i = 0; i < n_cells; i++)
		order[i] = cells[i].cell;

	g_free(cells);
	g_free(depth);
	g_free(gy);
	g_free(gx);
	return n_cells;
}
