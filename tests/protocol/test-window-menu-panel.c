/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * argv[2]: polo-shell-ui. With a panel reserving the top of the output, the
 * window menu still opens where it was asked for, and not that much lower.
 * POLO_TEST_CAPTURE_DIR keeps the pictures as .ppm files.
 */
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "harness.h"
#include "weston-output-capture-client-protocol.h"

#define PANEL_HEIGHT 60

static struct weston_capture_v1 *capture;
static int cap_width, cap_height;
static int cap_done;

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
						  PANEL_HEIGHT);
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
global(void *data, struct wl_registry *registry, uint32_t name,
       const char *interface, uint32_t version)
{
	if (strcmp(interface, weston_capture_v1_interface.name) == 0)
		capture = wl_registry_bind(registry, name,
					   &weston_capture_v1_interface, 1);
}

static void
global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
}

static const struct wl_registry_listener registry_listener = { global,
							       global_remove };

static void
source_format(void *data, struct weston_capture_source_v1 *s, uint32_t format)
{
}

static void
source_size(void *data, struct weston_capture_source_v1 *s, int32_t w,
	    int32_t h)
{
	cap_width = w;
	cap_height = h;
}

static void
source_complete(void *data, struct weston_capture_source_v1 *s)
{
	cap_done = 1;
}

static void
source_retry(void *data, struct weston_capture_source_v1 *s)
{
	cap_done = 2;
}

static void
source_failed(void *data, struct weston_capture_source_v1 *s, const char *msg)
{
	cap_done = 3;
}

static const struct weston_capture_source_v1_listener source_listener = {
	.format = source_format,
	.size = source_size,
	.complete = source_complete,
	.retry = source_retry,
	.failed = source_failed,
};

static uint32_t *
screenshot(struct harness *h, const char *name)
{
	struct weston_capture_source_v1 *source = weston_capture_v1_create(
		capture, h->outputs[0], WESTON_CAPTURE_V1_SOURCE_FRAMEBUFFER);
	uint32_t *pixels = NULL;

	weston_capture_source_v1_add_listener(source, &source_listener, NULL);
	harness_roundtrip(h);
	CHECK(cap_width > 0, "no capture size");
	size_t size = (size_t)cap_width * cap_height * 4;
	int fd = memfd_create("capture", MFD_CLOEXEC);

	CHECK(fd >= 0 && ftruncate(fd, size) == 0, "capture buffer");
	pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(h->shm, fd, size);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(
		pool, 0, cap_width, cap_height, cap_width * 4,
		WL_SHM_FORMAT_XRGB8888);

	for (int attempt = 0; attempt < 20; attempt++) {
		cap_done = 0;
		weston_capture_source_v1_capture(source, buffer);
		for (int i = 0; i < 200 && !cap_done; i++) {
			struct timespec ts = { 0, 5 * 1000000L };

			harness_roundtrip(h);
			nanosleep(&ts, NULL);
		}
		if (cap_done == 1)
			break;
	}
	CHECK(cap_done == 1, "capture ended with %d", cap_done);
	wl_buffer_destroy(buffer);
	wl_shm_pool_destroy(pool);
	weston_capture_source_v1_destroy(source);
	close(fd);

	const char *dir = getenv("POLO_TEST_CAPTURE_DIR");

	if (dir) {
		char path[512];

		snprintf(path, sizeof path, "%s/%s.ppm", dir, name);
		FILE *f = fopen(path, "w");

		CHECK(f, "cannot write %s", path);
		fprintf(f, "P6\n%d %d\n255\n", cap_width, cap_height);
		for (int i = 0; i < cap_width * cap_height; i++) {
			fputc((pixels[i] >> 16) & 0xff, f);
			fputc((pixels[i] >> 8) & 0xff, f);
			fputc(pixels[i] & 0xff, f);
		}
		fclose(f);
	}
	return pixels;
}

static void
settle(struct harness *h, int ms)
{
	struct timespec ts = { 0, 20 * 1000000L };

	for (int i = 0; i < ms / 20; i++) {
		harness_roundtrip(h);
		nanosleep(&ts, NULL);
	}
	harness_wait_repaint(h);
}

static void
escape(struct harness *h)
{
	harness_key(h, KEY_ESC, true);
	harness_key(h, KEY_ESC, false);
	settle(h, 300);
}

/* The first row from the top where a run of the given columns changed. */
static int
menu_top(const uint32_t *a, const uint32_t *b, int x)
{
	for (int row = 0; row < cap_height; row++) {
		int n = 0;

		for (int col = x; col < x + 40 && col < cap_width; col++)
			if ((a[row * cap_width + col] & 0xffffff) !=
			    (b[row * cap_width + col] & 0xffffff))
				n++;
		if (n >= 30)
			return row;
	}
	return -1;
}

static int
wait_menu_top(struct harness *h, const uint32_t *before, int x,
	      const char *name)
{
	uint32_t *after = screenshot(h, name);
	int top = menu_top(before, after, x);

	for (int i = 0; i < 100 && top < 0; i++) {
		settle(h, 100);
		after = screenshot(h, name);
		top = menu_top(before, after, x);
	}
	return top;
}

int
main(int argc, char **argv)
{
	struct harness *h;
	struct harness_window *a;
	struct panel p;
	uint32_t *before;
	int top;

	CHECK(argc >= 3, "usage: %s POLO POLO-SHELL-UI", argv[0]);
	setenv("POLO_SHELL_UI", argv[2], 1);
	h = harness_start(argc, argv);
	for (int i = 0; i < 200 && h->shell_ui_binds == 0; i++)
		settle(h, 20);
	CHECK(h->shell_ui_binds == 1, "polo-shell-ui did not bind");
	struct wl_registry *registry = wl_display_get_registry(h->display);

	wl_registry_add_listener(registry, &registry_listener, NULL);
	harness_roundtrip(h);
	CHECK(capture, "no weston_capture_v1");

	p = (struct panel){ .h = h };
	p.surface = wl_compositor_create_surface(h->compositor);
	p.layer_surface = zwlr_layer_shell_v1_get_layer_surface(
		h->layer_shell, p.surface, NULL, ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		"panel");
	zwlr_layer_surface_v1_add_listener(p.layer_surface, &panel_listener,
					   &p);
	zwlr_layer_surface_v1_set_anchor(
		p.layer_surface,
		ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
			ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
			ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_size(p.layer_surface, 0, PANEL_HEIGHT);
	zwlr_layer_surface_v1_set_exclusive_zone(p.layer_surface, PANEL_HEIGHT);
	wl_surface_commit(p.surface);
	for (int i = 0; i < 20 && !harness_layer_info(h, p.surface)->mapped;
	     i++)
		harness_roundtrip(h);
	CHECK(harness_layer_info(h, p.surface)->mapped,
	      "the panel is not mapped");

	a = harness_window_create(h, 500, 400, "alpha");
	settle(h, 300);
	const struct harness_window_info *info = harness_window_info(a);
	int x = info->x, y = info->y;

	before = screenshot(h, "before");

	harness_key(h, KEY_LEFTALT, true);
	harness_key(h, KEY_SPACE, true);
	harness_key(h, KEY_SPACE, false);
	harness_key(h, KEY_LEFTALT, false);
	top = wait_menu_top(h, before, x + 20, "alt-space");
	CHECK(top >= 0, "Alt-Space: no menu on screen");
	CHECK(top >= y - 2 && top <= y + 2,
	      "Alt-Space: the menu starts at y %d, not at the window's top %d",
	      top, y);
	escape(h);

	xdg_toplevel_show_window_menu(a->xdg_toplevel, h->seat, 0, 200, 150);
	harness_roundtrip(h);
	top = wait_menu_top(h, before, x + 220, "show-window-menu");
	CHECK(top >= 0, "show_window_menu: no menu on screen");
	CHECK(top >= y + 148 && top <= y + 152,
	      "show_window_menu: the menu starts at y %d, not at %d", top,
	      y + 150);
	escape(h);

	harness_window_destroy(a);
	zwlr_layer_surface_v1_destroy(p.layer_surface);
	wl_surface_destroy(p.surface);
	wl_buffer_destroy(p.buffer);
	wl_registry_destroy(registry);
	harness_roundtrip(h);
	CHECK(harness_stop(h) == 0, "polo did not stop cleanly");
	return 0;
}
