/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * libpolo-fx: per-frame effect mathematics (Wobbly Windows, Magic Lamp,
 * deformation grids), ported from my picom wobbly branch.
 *
 * C side of vapi/polo-fx.vapi. Must not include libweston, Wayland or X
 * headers.
 */

#ifndef POLO_FX_H
#define POLO_FX_H

#include <glib.h>

G_BEGIN_DECLS

#define POLO_FX_GRID_MAX_VERTICES 65535
#define POLO_FX_WOBBLY_MARGIN 100

typedef struct {
	guint cols;
	guint rows;
	int n_floats;
	float *vertices;
} PoloFxGrid;

typedef struct {
	double x;
	double y;
} PoloFxVec2;

typedef struct {
	int x;
	int y;
} PoloFxOrigin;

typedef struct {
	int width;
	int height;
} PoloFxSize;

typedef struct {
	double stiffness;
	double drag;
	double move_factor;
	double min_velocity;
	double max_velocity;
	double stop_velocity;
	double min_acceleration;
	double max_acceleration;
	double stop_acceleration;
	int x_tessellation;
	int y_tessellation;
} PoloFxWobblyParameters;

#define POLO_FX_WOBBLY_PRESET_COUNT 5

typedef struct _PoloFxWobbly PoloFxWobbly;

typedef enum {
	POLO_FX_MAGIC_LAMP_BOTTOM,
	POLO_FX_MAGIC_LAMP_TOP,
	POLO_FX_MAGIC_LAMP_LEFT,
	POLO_FX_MAGIC_LAMP_RIGHT,
} PoloFxMagicLampDirection;

typedef struct {
	double progress;
	PoloFxMagicLampDirection direction;
	PoloFxVec2 origin;
	PoloFxVec2 size;
	PoloFxVec2 target;
	PoloFxVec2 target_size;
} PoloFxMagicLamp;

typedef enum {
	POLO_FX_CUBE_DEFORM_NONE,
	POLO_FX_CUBE_DEFORM_CYLINDER,
	POLO_FX_CUBE_DEFORM_STAR,
} PoloFxCubeDeform;

typedef struct {
	int sides;
	double rotation;
	double offset_y;
	double offset_z;
	double zoom;
	double ease;
	PoloFxCubeDeform deform;
	PoloFxVec2 origin;
	PoloFxVec2 size;
} PoloFxCube;

typedef struct {
	double progress;
	PoloFxMagicLampDirection direction;
	PoloFxVec2 origin;
	PoloFxVec2 size;
	PoloFxVec2 target;
	PoloFxVec2 target_size;
} PoloFxSqueezimize;

/* NULL unless 2 <= cols, 2 <= rows and cols * rows <= the limit. */
PoloFxGrid *
polo_fx_grid_new(guint cols, guint rows);

void
polo_fx_grid_free(PoloFxGrid *grid);

void
polo_fx_grid_set_rect(PoloFxGrid *grid, float x, float y, float width,
		      float height);

void
polo_fx_grid_set_bezier(PoloFxGrid *grid, const PoloFxVec2 points[16]);

void
polo_fx_grid_set_subgrid(PoloFxGrid *grid, const PoloFxGrid *source,
		 float u0, float v0, float u1, float v1);

PoloFxWobbly *
polo_fx_wobbly_new(void);

PoloFxWobblyParameters
polo_fx_wobbly_parameters_for_level(int level);

void
polo_fx_wobbly_free(PoloFxWobbly *wobbly);

void
polo_fx_wobbly_start(PoloFxWobbly *wobbly, PoloFxOrigin origin,
		     PoloFxSize size, PoloFxWobblyParameters parameters,
		     double anchor_u, double anchor_v);

gboolean
polo_fx_wobbly_advance(PoloFxWobbly *wobbly, PoloFxOrigin origin,
		       PoloFxSize size, double elapsed_ms);

PoloFxVec2
polo_fx_wobbly_point(const PoloFxVec2 *points, double x, double y);

void
polo_fx_wobbly_fill_grid(const PoloFxWobbly *wobbly, PoloFxGrid *grid);

void
polo_fx_wobbly_set_ease_out(PoloFxWobbly *wobbly, gboolean ease);

void
polo_fx_wobbly_set_fade(PoloFxWobbly *wobbly, double elapsed_ms,
			double total_ms);

double
polo_fx_magic_lamp_advance(double progress, gboolean restoring,
			   double elapsed_ms, double duration_ms);

PoloFxVec2
polo_fx_magic_lamp_point(const PoloFxMagicLamp *lamp, PoloFxVec2 source);

void
polo_fx_magic_lamp_grid_size(const PoloFxMagicLamp *lamp, guint *cols,
			     guint *rows);

void
polo_fx_magic_lamp_fill_grid(const PoloFxMagicLamp *lamp, PoloFxGrid *grid);

void
polo_fx_blur(guint8 *pixels, int width, int height, int stride, int radius);

void
polo_fx_dim(guint8 *pixels, int width, int height, int stride, double amount);

void
polo_fx_downscale(const guint8 *src, int width, int height, int stride,
		  int factor, guint8 *dst, int dst_stride);

double
polo_fx_cube_side_angle(int sides);

double
polo_fx_cube_rest_offset_z(int sides);

gboolean
polo_fx_cube_point(const PoloFxCube *cube, int side, PoloFxVec2 local,
		   PoloFxVec2 *screen);

gboolean
polo_fx_cube_side_facing(const PoloFxCube *cube, int side);

double
polo_fx_cube_side_depth(const PoloFxCube *cube, int side);

void
polo_fx_cube_side_order(const PoloFxCube *cube, int *order);

double
polo_fx_cube_shade(const PoloFxCube *cube, int side, PoloFxVec2 local);

void
polo_fx_cube_fill_shade(const PoloFxCube *cube, int side, guint8 *pixels,
			int width, int height, int stride);

void
polo_fx_cube_grid_size(const PoloFxCube *cube, double width, double height,
		       double spacing, guint *cols, guint *rows);

gboolean
polo_fx_cube_fill_grid(const PoloFxCube *cube, int side, double view_x,
		       double view_y, double view_width, double view_height,
		       double clip_x, double clip_y, double clip_width,
		       double clip_height, PoloFxGrid *grid);

PoloFxVec2
polo_fx_cube_sky_uv(const PoloFxCube *cube, PoloFxVec2 screen,
		    gboolean mirror);

/* The sky behind the cube as screen positions over the output, sampling a
 * texture that holds the panorama twice side by side (sky_texture ()), so
 * that no grid cell spans the panorama's wrap. dome: Wayfire's skydome rows;
 * otherwise the whole sphere, as cubemap_equirect () lays it out. */
void
polo_fx_cube_fill_sky_grid(const PoloFxCube *cube, gboolean mirror,
			   gboolean dome, PoloFxGrid *grid);

/* width x height pixels into a 2 * width wide texture, twice. */
void
polo_fx_cube_sky_texture(const guint8 *src, int width, int height,
			 int stride, guint8 *dst, int dst_stride);

/* Wayfire's 4x3 cubemap cross, in +X,-X,+Y,-Y,+Z,-Z order. */
PoloFxVec2
polo_fx_cube_cubemap_uv(double x, double y, double z);

/* The cross as one equirectangular panorama: u the angle around the
 * vertical axis, v from the top pole down. */
gboolean
polo_fx_cube_cubemap_equirect(const guint8 *src, int width, int height,
			      int stride, guint8 *dst, int dst_width,
			      int dst_height, int dst_stride);

/* A point of the window, u and v over it, on screen at progress. */
PoloFxVec2
polo_fx_squeezimize_point(const PoloFxSqueezimize *sq, PoloFxVec2 window);

/* Wayfire's shader: the window point a screen point shows; FALSE where the
 * shader discards it. */
gboolean
polo_fx_squeezimize_texture_at(const PoloFxSqueezimize *sq, PoloFxVec2 screen,
			       PoloFxVec2 *window);

void
polo_fx_squeezimize_grid_size(const PoloFxSqueezimize *sq, guint *cols,
			      guint *rows);

void
polo_fx_squeezimize_fill_grid(const PoloFxSqueezimize *sq, PoloFxGrid *grid);

/* Linear, as Wayfire's squeezimize_duration; restoring runs back to 0. */
double
polo_fx_squeezimize_advance(double progress, gboolean restoring,
			    double elapsed_ms, double duration_ms);

/* Compiz's Airplane. progress: 0 the window as it is, 1 flown away; origin
 * and size: the window's frame; screen_size: its output; target: where the
 * airplane flies to, or from when opening. */
typedef struct {
	double progress;
	gboolean opening;
	PoloFxVec2 origin;
	PoloFxVec2 size;
	PoloFxVec2 screen_size;
	PoloFxVec2 target;
	double path_length;
} PoloFxAirplane;

/* A point of the window, in pixels from its frame's corner: where it is on
 * screen and how far towards the viewer. */
gboolean
polo_fx_airplane_point(const PoloFxAirplane *a, PoloFxVec2 window,
		       PoloFxVec2 *screen, double *depth);

double
polo_fx_airplane_opacity(const PoloFxAirplane *a);

/* The grid for a view on x, y, width x height. */
void
polo_fx_airplane_grid_size(const PoloFxAirplane *a, double x, double y,
			   double width, double height, guint *cols,
			   guint *rows);

/* Fills the grid and writes its cells that lie on the window, back to
 * front, into order, which holds (cols - 1) x (rows - 1); returns how many. */
guint
polo_fx_airplane_fill_grid(const PoloFxAirplane *a, double x, double y,
			   double width, double height, PoloFxGrid *grid,
			   guint32 *order);

G_END_DECLS

#endif /* POLO_FX_H */
