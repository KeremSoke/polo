/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Panels on every edge of the output: pushing the pointer against or past
 * an edge, also by a fraction of a pixel as mice do, leaves it inside the
 * panel as the panel's client sees it.
 */
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "harness.h"

static struct wl_surface *seen_focus;
static double seen_x, seen_y;

static void
pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial,
	      struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y)
{
	seen_focus = surface;
	seen_x = wl_fixed_to_double(x);
	seen_y = wl_fixed_to_double(y);
}

static void
pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial,
	      struct wl_surface *surface)
{
	seen_focus = NULL;
}

static void
pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time,
	       wl_fixed_t x, wl_fixed_t y)
{
	seen_x = wl_fixed_to_double(x);
	seen_y = wl_fixed_to_double(y);
}

static void
pointer_button(void *data, struct wl_pointer *pointer, uint32_t serial,
	       uint32_t time, uint32_t button, uint32_t state)
{
}

static void
pointer_axis(void *data, struct wl_pointer *pointer, uint32_t time,
	     uint32_t axis, wl_fixed_t value)
{
}

static void
pointer_frame(void *data, struct wl_pointer *pointer)
{
}

static void
pointer_axis_source(void *data, struct wl_pointer *pointer, uint32_t source)
{
}

static void
pointer_axis_stop(void *data, struct wl_pointer *pointer, uint32_t time,
		  uint32_t axis)
{
}

static void
pointer_axis_discrete(void *data, struct wl_pointer *pointer, uint32_t axis,
		      int32_t discrete)
{
}

static void
pointer_axis_value120(void *data, struct wl_pointer *pointer, uint32_t axis,
		      int32_t value120)
{
}

static void
pointer_axis_relative_direction(void *data, struct wl_pointer *pointer,
				uint32_t axis, uint32_t direction)
{
}

static const struct wl_pointer_listener pointer_listener = {
	.enter = pointer_enter,
	.leave = pointer_leave,
	.motion = pointer_motion,
	.button = pointer_button,
	.axis = pointer_axis,
	.frame = pointer_frame,
	.axis_source = pointer_axis_source,
	.axis_stop = pointer_axis_stop,
	.axis_discrete = pointer_axis_discrete,
	.axis_value120 = pointer_axis_value120,
	.axis_relative_direction = pointer_axis_relative_direction,
};

#define THICKNESS 30

struct panel {
	struct harness *h;
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer_surface;
	struct wl_buffer *buffer;
	bool mapped;
};

static void
panel_configure(void *data, struct zwlr_layer_surface_v1 *ls, uint32_t serial,
		uint32_t width, uint32_t height)
{
	struct panel *p = data;

	zwlr_layer_surface_v1_ack_configure(ls, serial);
	if (!p->mapped) {
		p->buffer = harness_buffer_create(p->h->shm, (int)width,
						  (int)height);
		wl_surface_attach(p->surface, p->buffer, 0, 0);
		p->mapped = true;
	}
	wl_surface_commit(p->surface);
}

static void
panel_closed(void *data, struct zwlr_layer_surface_v1 *ls)
{
}

static const struct zwlr_layer_surface_v1_listener panel_listener = {
	panel_configure,
	panel_closed,
};

static void
panel_create(struct harness *h, struct panel *p, uint32_t anchor, int width,
	     int height)
{
	*p = (struct panel){ .h = h };
	p->surface = wl_compositor_create_surface(h->compositor);
	p->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
		h->layer_shell, p->surface, NULL, ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		"panel");
	zwlr_layer_surface_v1_add_listener(p->layer_surface, &panel_listener,
					   p);
	zwlr_layer_surface_v1_set_anchor(p->layer_surface, anchor);
	zwlr_layer_surface_v1_set_size(p->layer_surface, width, height);
	zwlr_layer_surface_v1_set_exclusive_zone(p->layer_surface, THICKNESS);
	wl_surface_commit(p->surface);
	for (int i = 0; i < 20 && !harness_layer_info(h, p->surface)->mapped;
	     i++)
		harness_roundtrip(h);
	CHECK(harness_layer_info(h, p->surface)->mapped,
	      "a panel is not mapped");
}

static void
panel_destroy(struct panel *p)
{
	zwlr_layer_surface_v1_destroy(p->layer_surface);
	wl_surface_destroy(p->surface);
	wl_buffer_destroy(p->buffer);
}

static void
settle(struct harness *h)
{
	for (int i = 0; i < 6; i++) {
		harness_roundtrip(h);
		usleep(10000);
	}
}

static int failures;

/* What the panel's client sees: the pointer inside its surface. */
static void
check(struct harness *h, struct panel *p, const char *where, int width,
      int height)
{
	bool inside = seen_focus == p->surface && seen_x >= 0 &&
		seen_x < width && seen_y >= 0 && seen_y < height;

	fprintf(stderr, "%s: the panel sees %s at %.4f,%.4f of %dx%d\n", where,
		seen_focus == p->surface ? "the pointer" : "no pointer", seen_x,
		seen_y, width, height);
	if (!inside)
		failures++;
}

static void
push(struct harness *h, struct panel *p, const char *where, double from_x,
     double from_y, double to_x, double to_y, int width, int height)
{
	polo_test_v1_move_pointer_output(h->test, "headless0",
					 wl_fixed_from_double(from_x),
					 wl_fixed_from_double(from_y));
	settle(h);
	polo_test_v1_move_pointer_output(h->test, "headless0",
					 wl_fixed_from_double(to_x),
					 wl_fixed_from_double(to_y));
	settle(h);
	check(h, p, where, width, height);
}

int
main(int argc, char **argv)
{
	struct harness *h = harness_start(argc, argv);
	struct panel top, bottom, left, right;
	const uint32_t T = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP,
		       B = ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM,
		       L = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT,
		       R = ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;

	struct wl_pointer *pointer = wl_seat_get_pointer(h->seat);

	wl_pointer_add_listener(pointer, &pointer_listener, NULL);
	panel_create(h, &top, T | L | R, 0, THICKNESS);
	panel_create(h, &bottom, B | L | R, 0, THICKNESS);
	panel_create(h, &left, L, THICKNESS, 200);
	panel_create(h, &right, R, THICKNESS, 200);

	push(h, &top, "top, y 0", 500, 100, 500, 0, 1024, THICKNESS);
	push(h, &top, "top, y -0.4", 500, 100, 500, -0.4, 1024, THICKNESS);
	push(h, &top, "top, y -20", 500, 100, 500, -20, 1024, THICKNESS);
	push(h, &bottom, "bottom, y 767", 500, 600, 500, 767, 1024, THICKNESS);
	push(h, &bottom, "bottom, y 767.6", 500, 600, 500, 767.6, 1024,
	     THICKNESS);
	push(h, &bottom, "bottom, y 790", 500, 600, 500, 790, 1024, THICKNESS);
	push(h, &left, "left, x -0.4", 100, 384, -0.4, 384, THICKNESS, 200);
	push(h, &left, "left, x -20", 100, 384, -20, 384, THICKNESS, 200);
	push(h, &right, "right, x 1023.6", 900, 384, 1023.6, 384, THICKNESS,
	     200);
	push(h, &right, "right, x 1050", 900, 384, 1050, 384, THICKNESS, 200);

	CHECK(failures == 0, "%d positions at the edge are outside the panel",
	      failures);
	wl_pointer_release(pointer);
	panel_destroy(&top);
	panel_destroy(&bottom);
	panel_destroy(&left);
	panel_destroy(&right);
	harness_roundtrip(h);
	CHECK(harness_stop(h) == 0, "polo did not stop cleanly");
	return 0;
}
