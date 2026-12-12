/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Changing org.mate.peripherals-mouse cursor-size redraws Polo's own arrow and
 * a cursor shape a window asked for, without a new session. Skips without an
 * Xcursor theme that has more than one size.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <X11/Xcursor/Xcursor.h>

#include "cursor-shape-v1-client-protocol.h"
#include "harness.h"

#define BOX 96

static struct wp_cursor_shape_manager_v1 *manager;
static int pointer_x, pointer_y;

static void
global(void *data, struct wl_registry *registry, uint32_t name,
       const char *interface, uint32_t version)
{
	if (strcmp(interface, wp_cursor_shape_manager_v1_interface.name) == 0)
		manager = wl_registry_bind(
			registry, name, &wp_cursor_shape_manager_v1_interface, 1);
}

static void
global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
}

static const struct wl_registry_listener registry_listener = { global,
							       global_remove };

static void
pause_ms(struct harness *h, int ms)
{
	struct timespec tick = { 0, 20 * 1000000L };

	for (int i = 0; i < ms / 20; i++) {
		harness_roundtrip(h);
		nanosleep(&tick, NULL);
	}
}

/* The box under the pointer, once a reload has had time to land. */
static uint32_t *
shot(struct harness *h)
{
	int width, height;
	uint32_t *pixels, *box = malloc(BOX * BOX * 4);

	pause_ms(h, 300);
	pixels = harness_capture(h, &width, &height);
	CHECK(pixels != NULL, "no capture");
	CHECK(pointer_x + BOX < width && pointer_y + BOX < height,
	      "the box leaves the output");
	for (int y = 0; y < BOX; y++)
		memcpy(box + y * BOX, pixels + (pointer_y + y) * width + pointer_x,
		       BOX * 4);
	free(pixels);
	return box;
}

static int
differ(const uint32_t *a, const uint32_t *b)
{
	int n = 0;

	for (int i = 0; i < BOX * BOX; i++)
		n += (a[i] & 0xffffff) != (b[i] & 0xffffff);
	return n;
}

static int
theme_width(const char *name, int size)
{
	XcursorImage *image = XcursorLibraryLoadImage(name, "default", size);
	int width = image ? (int)image->width : 0;

	if (image)
		XcursorImageDestroy(image);
	return width;
}

int
main(int argc, char **argv)
{
	if (!theme_width("left_ptr", 24) ||
	    theme_width("left_ptr", 24) == theme_width("left_ptr", 64) ||
	    theme_width("xterm", 24) == theme_width("xterm", 64)) {
		printf("no cursor theme with two sizes to test with\n");
		return 77;
	}

	struct harness *h = harness_start(argc, argv);
	struct wl_registry *registry = wl_display_get_registry(h->display);

	wl_registry_add_listener(registry, &registry_listener, NULL);
	harness_roundtrip(h);
	CHECK(manager, "no wp_cursor_shape_manager_v1");
	harness_set_setting(h, "org.mate.peripherals-mouse", "cursor-theme", "'default'");
	harness_set_setting(h, "org.mate.peripherals-mouse", "cursor-size", "24");

	struct harness_window *w = harness_window_create(h, 400, 300, "shapes");
	const struct harness_window_info *info = harness_window_info(w);

	pointer_x = info->x > BOX + 20 ? info->x - BOX - 10 : info->x + 410;
	pointer_y = info->y + 50;
	harness_move_pointer(h, pointer_x, pointer_y);
	harness_roundtrip(h);
	CHECK(h->pointer_focus == NULL, "the pointer is on a window");
	uint32_t *small = shot(h);

	harness_set_setting(h, "org.mate.peripherals-mouse", "cursor-size", "64");
	uint32_t *large = shot(h);

	CHECK(differ(small, large) > 0, "the arrow did not change with the size");

	pointer_x = info->x + 50;
	pointer_y = info->y + 50;
	harness_move_pointer(h, pointer_x, pointer_y);
	harness_roundtrip(h);
	CHECK(h->pointer_focus == w->surface, "the pointer is not on the window");
	uint32_t serial = h->pointer_enter_serial;
	struct wp_cursor_shape_device_v1 *device =
		wp_cursor_shape_manager_v1_get_pointer(manager, h->pointer);

	wl_pointer_set_cursor(h->pointer, serial, NULL, 0, 0);
	uint32_t *hidden = shot(h);

	wp_cursor_shape_device_v1_set_shape(device, serial,
					    WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT);
	uint32_t *text_large = shot(h);

	CHECK(differ(hidden, text_large) > 0, "the text shape draws nothing");
	harness_set_setting(h, "org.mate.peripherals-mouse", "cursor-size", "24");
	uint32_t *text_small = shot(h);

	CHECK(differ(hidden, text_small) > 0, "the text shape went away");
	CHECK(differ(text_large, text_small) > 0,
	      "the text shape did not change with the size");

	free(small);
	free(large);
	free(hidden);
	free(text_large);
	free(text_small);
	wp_cursor_shape_device_v1_destroy(device);
	wp_cursor_shape_manager_v1_destroy(manager);
	wl_registry_destroy(registry);
	harness_window_destroy(w);
	harness_roundtrip(h);
	CHECK(harness_stop(h) == 0, "polo did not stop cleanly");
	return 0;
}
