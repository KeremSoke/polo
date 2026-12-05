/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Two outputs: xdg_toplevel.set_fullscreen with an output puts the window on
 * that output, whether it was mapped already or asked before its first frame,
 * as SDL does.
 */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "harness.h"

static void
settle(struct harness *h)
{
	for (int i = 0; i < 10; i++) {
		harness_roundtrip(h);
		usleep(10000);
	}
}

static struct wl_output *entered_output;
static int early_w, early_h;
static uint32_t early_serial;

static void
surface_enter(void *data, struct wl_surface *surface, struct wl_output *output)
{
	entered_output = output;
}

static void
surface_leave(void *data, struct wl_surface *surface, struct wl_output *output)
{
	if (entered_output == output)
		entered_output = NULL;
}

static const struct wl_surface_listener surface_listener = {
	.enter = surface_enter,
	.leave = surface_leave,
};

static void
early_surface_configure(void *data, struct xdg_surface *xdg, uint32_t serial)
{
	early_serial = serial;
}

static const struct xdg_surface_listener early_listener = {
	early_surface_configure,
};

static void
early_toplevel_configure(void *data, struct xdg_toplevel *top, int32_t width,
			 int32_t height, struct wl_array *states)
{
	early_w = width;
	early_h = height;
}

static void
early_toplevel_close(void *data, struct xdg_toplevel *top)
{
}

static const struct xdg_toplevel_listener early_toplevel_listener = {
	.configure = early_toplevel_configure,
	.close = early_toplevel_close,
};

int
main(int argc, char **argv)
{
	struct harness *h;
	struct harness_window *a;

	setenv("POLO_TEST_TWO_OUTPUTS", "1", 1);
	h = harness_start(argc, argv);
	CHECK(h->n_outputs == 2, "%d outputs", h->n_outputs);

	a = harness_window_create(h, 400, 300, "mapped");
	CHECK(harness_window_info(a)->x < HARNESS_OUTPUT_WIDTH,
	      "the window did not start on the first output");
	xdg_toplevel_set_fullscreen(a->xdg_toplevel, h->outputs[1]);
	settle(h);
	CHECK(harness_window_info(a)->x == HARNESS_OUTPUT_WIDTH,
	      "mapped: fullscreen at x %d, not on the second output",
	      harness_window_info(a)->x);
	harness_window_destroy(a);
	settle(h);

	struct wl_surface *surface =
		wl_compositor_create_surface(h->compositor);
	struct xdg_surface *xdg =
		xdg_wm_base_get_xdg_surface(h->wm_base, surface);
	struct xdg_toplevel *top = xdg_surface_get_toplevel(xdg);

	wl_surface_add_listener(surface, &surface_listener, NULL);
	xdg_surface_add_listener(xdg, &early_listener, NULL);
	xdg_toplevel_add_listener(top, &early_toplevel_listener, NULL);
	xdg_toplevel_set_fullscreen(top, h->outputs[1]);
	wl_surface_commit(surface);
	for (int i = 0; i < 20 && early_serial == 0; i++)
		harness_roundtrip(h);
	CHECK(early_serial != 0, "no first configure");
	xdg_surface_ack_configure(xdg, early_serial);

	struct wl_buffer *buffer = harness_buffer_create(
		h->shm, HARNESS_OUTPUT_WIDTH, HARNESS_OUTPUT_HEIGHT);

	wl_surface_attach(surface, buffer, 0, 0);
	wl_surface_commit(surface);
	settle(h);
	CHECK(entered_output == h->outputs[1],
	      "early: the fullscreen window is not on the second output");

	xdg_toplevel_destroy(top);
	xdg_surface_destroy(xdg);
	wl_surface_destroy(surface);
	wl_buffer_destroy(buffer);
	harness_roundtrip(h);
	CHECK(harness_stop(h) == 0, "polo did not stop cleanly");
	printf("ok\n");
	return 0;
}
