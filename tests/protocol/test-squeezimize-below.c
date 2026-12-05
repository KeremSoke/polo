/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Squeezimize into a task-bar button on a bottom panel with another output
 * below: the window squeezes into the button and is not drawn past its far
 * edge, so nothing slides through the panel onto the output below.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "harness.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

#define PANEL_HEIGHT 30
#define WINDOW_COLOUR 0x3070c0u

static struct zwlr_foreign_toplevel_manager_v1 *manager;
static struct zwlr_foreign_toplevel_handle_v1 *handles[16];
static char *titles[16];
static int n_handles;
static uint32_t panel_width, panel_height;

static void
handle_title(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle,
	     const char *title)
{
	for (int i = 0; i < n_handles; i++) {
		if (handles[i] == handle) {
			free(titles[i]);
			titles[i] = strdup(title);
		}
	}
}

static void
handle_app_id(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle,
	      const char *app_id)
{
}

static void
handle_output(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle,
	      struct wl_output *output)
{
}

static void
handle_state(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle,
	     struct wl_array *state)
{
}

static void
handle_done(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle)
{
}

static void
handle_closed(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle)
{
}

static void
handle_parent(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle,
	      struct zwlr_foreign_toplevel_handle_v1 *parent)
{
}

static const struct zwlr_foreign_toplevel_handle_v1_listener handle_listener = {
	handle_title, handle_app_id, handle_output, handle_output,
	handle_state, handle_done,   handle_closed, handle_parent,
};

static void
manager_toplevel(void *data, struct zwlr_foreign_toplevel_manager_v1 *m,
		 struct zwlr_foreign_toplevel_handle_v1 *handle)
{
	CHECK(n_handles < 16, "too many toplevels");
	handles[n_handles++] = handle;
	zwlr_foreign_toplevel_handle_v1_add_listener(handle, &handle_listener,
						     NULL);
}

static void
manager_finished(void *data, struct zwlr_foreign_toplevel_manager_v1 *m)
{
}

static const struct zwlr_foreign_toplevel_manager_v1_listener
	manager_listener = {
		manager_toplevel,
		manager_finished,
	};

static void
registry_global(void *data, struct wl_registry *registry, uint32_t name,
		const char *interface, uint32_t version)
{
	if (strcmp(interface,
		   zwlr_foreign_toplevel_manager_v1_interface.name) == 0) {
		manager = wl_registry_bind(
			registry, name,
			&zwlr_foreign_toplevel_manager_v1_interface, 3);
		zwlr_foreign_toplevel_manager_v1_add_listener(
			manager, &manager_listener, NULL);
	}
}

static void
registry_remove(void *data, struct wl_registry *registry, uint32_t name)
{
}

static const struct wl_registry_listener registry_listener = {
	registry_global,
	registry_remove,
};

static void
panel_configure(void *data, struct zwlr_layer_surface_v1 *layer_surface,
		uint32_t serial, uint32_t width, uint32_t height)
{
	zwlr_layer_surface_v1_ack_configure(layer_surface, serial);
	panel_width = width;
	panel_height = height;
}

static void
panel_closed(void *data, struct zwlr_layer_surface_v1 *layer_surface)
{
}

static const struct zwlr_layer_surface_v1_listener panel_listener = {
	panel_configure,
	panel_closed,
};

static struct zwlr_foreign_toplevel_handle_v1 *
handle_for(struct harness *h, const char *title)
{
	for (int attempt = 0; attempt < 20; attempt++) {
		for (int i = 0; i < n_handles; i++) {
			if (titles[i] && strcmp(titles[i], title) == 0)
				return handles[i];
		}
		harness_roundtrip(h);
	}
	return NULL;
}

static void
pause_ms(struct harness *h, int ms)
{
	struct timespec step = { 0, 10 * 1000000L };

	for (int i = 0; i < ms / 10; i++) {
		harness_roundtrip(h);
		nanosleep(&step, NULL);
	}
}

static void
paint(struct harness *h, struct harness_window *w)
{
	size_t size = (size_t)w->width * w->height * 4;
	int fd = memfd_create("squeezimize-window", MFD_CLOEXEC);

	CHECK(fd >= 0 && ftruncate(fd, (off_t)size) == 0, "no shm");
	uint32_t *pixels =
		mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);

	CHECK(pixels != MAP_FAILED, "mmap");
	for (size_t i = 0; i < size / 4; i++)
		pixels[i] = 0xff000000u | WINDOW_COLOUR;
	munmap(pixels, size);
	struct wl_shm_pool *pool = wl_shm_create_pool(h->shm, fd, (int)size);
	struct wl_buffer *buffer =
		wl_shm_pool_create_buffer(pool, 0, w->width, w->height,
					  w->width * 4, WL_SHM_FORMAT_ARGB8888);

	wl_shm_pool_destroy(pool);
	close(fd);
	wl_surface_attach(w->surface, buffer, 0, 0);
	wl_surface_damage_buffer(w->surface, 0, 0, w->width, w->height);
	if (w->buffer)
		wl_buffer_destroy(w->buffer);
	w->buffer = buffer;
	harness_wait_frame(h, w->surface);
}

static int
window_pixels(struct harness *h, int output, int from_y)
{
	int width, height, n = 0;
	uint32_t *pixels = harness_capture_output(h, output, &width, &height);

	CHECK(pixels, "cannot capture output %d", output);
	for (int y = from_y; y < height; y++)
		for (int x = 0; x < width; x++)
			if ((pixels[y * width + x] & 0xffffff) == WINDOW_COLOUR)
				n++;
	free(pixels);
	return n;
}

int
main(int argc, char **argv)
{
	setenv("POLO_TEST_RENDERER", "--renderer=gl", 1);
	setenv("POLO_TEST_TWO_OUTPUTS", "1", 1);
	struct harness *h = harness_start(argc, argv);

	CHECK(h->n_outputs == 2, "%d outputs", h->n_outputs);
	polo_test_v1_configure_output(h->test, 1, 1, 0, 0,
				      HARNESS_OUTPUT_HEIGHT);
	harness_roundtrip(h);
	harness_wait_repaint(h);
	harness_set_setting(h, "org.mate.polo.effects", "minimize-animation",
			    "'squeezimize'");
	harness_set_setting(h, "org.mate.polo.effects",
			    "squeezimize-duration-ms", "uint32 800");

	struct wl_surface *panel = wl_compositor_create_surface(h->compositor);
	struct zwlr_layer_surface_v1 *panel_layer =
		zwlr_layer_shell_v1_get_layer_surface(
			h->layer_shell, panel, h->outputs[0],
			ZWLR_LAYER_SHELL_V1_LAYER_TOP, "panel");

	zwlr_layer_surface_v1_add_listener(panel_layer, &panel_listener, NULL);
	zwlr_layer_surface_v1_set_anchor(
		panel_layer,
		ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
			ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
			ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_size(panel_layer, 0, PANEL_HEIGHT);
	zwlr_layer_surface_v1_set_exclusive_zone(panel_layer, PANEL_HEIGHT);
	wl_surface_commit(panel);
	harness_roundtrip(h);
	CHECK(panel_width > 0, "the panel was not configured");
	struct wl_buffer *panel_buffer = harness_buffer_create_colour(
		h->shm, (int)panel_width, PANEL_HEIGHT, 0xff202020);

	wl_surface_attach(panel, panel_buffer, 0, 0);
	wl_surface_damage_buffer(panel, 0, 0, (int)panel_width, PANEL_HEIGHT);
	harness_wait_frame(h, panel);
	CHECK(harness_layer_info(h, panel)->mapped, "the panel did not map");

	harness_move_pointer(h, 500, 300);
	struct harness_window *window =
		harness_window_create_decorated(h, 250, 150, "squeezed");

	paint(h, window);
	struct wl_registry *registry = wl_display_get_registry(h->display);

	wl_registry_add_listener(registry, &registry_listener, NULL);
	harness_roundtrip(h);
	CHECK(manager, "no zwlr_foreign_toplevel_manager_v1");
	struct zwlr_foreign_toplevel_handle_v1 *handle =
		handle_for(h, "squeezed");

	CHECK(handle, "the window has no task-bar handle");
	zwlr_foreign_toplevel_handle_v1_set_rectangle(handle, panel, 30, 4, 180,
						      22);
	harness_roundtrip(h);
	const struct harness_lamp_target *target = harness_lamp_target(window);
	int button_bottom = target->y + target->height;

	CHECK(target->known && target->source == 0 &&
		      button_bottom <= HARNESS_OUTPUT_HEIGHT,
	      "the target is %d,%d %dx%d", target->x, target->y, target->width,
	      target->height);

	xdg_toplevel_set_minimized(window->xdg_toplevel);
	harness_roundtrip(h);
	int drawn = 0, past = 0, below = 0;

	for (int i = 0; i < 40; i++) {
		drawn += window_pixels(h, 0, 0);
		past += window_pixels(h, 0, button_bottom);
		below += window_pixels(h, 1, 0);
		pause_ms(h, 25);
	}
	CHECK(drawn > 0, "the window did not squeeze");
	CHECK(past == 0, "the window slid %d pixels past the button", past);
	CHECK(below == 0, "the window slid onto the output below (%d pixels)",
	      below);

	for (int i = 0; i < n_handles; i++)
		zwlr_foreign_toplevel_handle_v1_destroy(handles[i]);
	zwlr_foreign_toplevel_manager_v1_destroy(manager);
	wl_registry_destroy(registry);
	harness_window_destroy(window);
	zwlr_layer_surface_v1_destroy(panel_layer);
	wl_surface_destroy(panel);
	wl_buffer_destroy(panel_buffer);
	harness_roundtrip(h);
	CHECK(harness_stop(h) == 0, "polo did not stop cleanly");
	return 0;
}
