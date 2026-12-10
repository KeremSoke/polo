/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A client may destroy a wl_shm buffer right after committing it, before
 * the compositor has drawn it (Qt does so on every resize step). The
 * window still shows that buffer instead of an empty texture.
 */

#include <stdlib.h>
#include <string.h>

#include "harness.h"

static const uint32_t colours[] = { 0xffe01010, 0xff1010e0, 0xff10c010 };

static uint32_t
pixel_at(struct harness *h, int x, int y)
{
	int width, height;
	uint32_t *pixels = harness_capture(h, &width, &height);

	CHECK(pixels, "no capture");
	CHECK(x >= 0 && y >= 0 && x < width && y < height,
	      "%d,%d is off the %dx%d output", x, y, width, height);
	uint32_t pixel = pixels[y * width + x] & 0xffffff;

	free(pixels);
	return pixel;
}

int
main(int argc, char **argv)
{
	if (argc > 2 && strcmp(argv[2], "gl") == 0)
		setenv("POLO_TEST_RENDERER", "--renderer=gl", 1);

	struct harness *h = harness_start(argc, argv);
	struct harness_window *w =
		harness_window_create(h, 300, 200, "destroyed buffer");

	harness_wait_repaint(h);
	for (int i = 0; i < 3; i++) {
		int width = 360 + 40 * i, height = 240 + 30 * i;
		uint32_t colour = colours[i];
		struct wl_buffer *buffer = harness_buffer_create_colour(
			h->shm, width, height, colour);

		wl_surface_attach(w->surface, buffer, 0, 0);
		wl_surface_damage_buffer(w->surface, 0, 0, width, height);
		wl_surface_commit(w->surface);
		wl_buffer_destroy(buffer);
		if (w->buffer)
			wl_buffer_destroy(w->buffer);
		w->buffer = NULL;
		w->width = width;
		w->height = height;
		harness_roundtrip(h);
		harness_wait_repaint(h);
		harness_roundtrip(h);

		const struct harness_window_info *info = harness_window_info(w);

		CHECK(info->known, "the window is gone");
		CHECK(info->width == width && info->height == height,
		      "the window is %dx%d, not %dx%d", info->width,
		      info->height, width, height);
		uint32_t shown = pixel_at(h, info->x + width - 20,
					  info->y + height - 20);

		CHECK(shown == (colour & 0xffffff),
		      "a buffer destroyed right after its commit shows %06x, "
		      "not %06x", shown, colour & 0xffffff);
	}

	harness_window_destroy(w);
	return harness_stop(h);
}
