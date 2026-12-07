/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A dialog over its parent stays over it after the parent is minimised and
 * restored from the task bar, with and without a minimise animation.
 */

#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "harness.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#define WINDOW_COLOUR 0x3070c0u
#define DIALOG_COLOUR 0x20a040u

static struct zwlr_foreign_toplevel_manager_v1 *manager;
static struct zwlr_foreign_toplevel_handle_v1 *handles[16];
static int n_handles;

static void
handle_noop(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle)
{
}

static void
handle_string(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle,
	      const char *value)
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
handle_parent(void *data, struct zwlr_foreign_toplevel_handle_v1 *handle,
	      struct zwlr_foreign_toplevel_handle_v1 *parent)
{
}

static const struct zwlr_foreign_toplevel_handle_v1_listener handle_listener = {
	handle_string, handle_string, handle_output, handle_output,
	handle_state,  handle_noop,   handle_noop,   handle_parent,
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

static const struct zwlr_foreign_toplevel_manager_v1_listener manager_listener = {
	manager_toplevel,
	manager_finished,
};

static void
registry_global(void *data, struct wl_registry *registry, uint32_t name,
		const char *interface, uint32_t version)
{
	if (strcmp(interface, zwlr_foreign_toplevel_manager_v1_interface.name) ==
	    0) {
		manager = wl_registry_bind(
			registry, name, &zwlr_foreign_toplevel_manager_v1_interface,
			3);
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
pause_ms(struct harness *h, int ms)
{
	struct timespec step = { 0, 10 * 1000000L };

	for (int i = 0; i < ms / 10; i++) {
		harness_roundtrip(h);
		nanosleep(&step, NULL);
	}
}

static void
paint(struct harness *h, struct harness_window *w, uint32_t colour)
{
	size_t size = (size_t)w->width * w->height * 4;
	int fd = memfd_create("lamp-cover", MFD_CLOEXEC);

	CHECK(fd >= 0 && ftruncate(fd, (off_t)size) == 0, "no shm");
	uint32_t *pixels =
		mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);

	CHECK(pixels != MAP_FAILED, "mmap");
	for (size_t i = 0; i < size / 4; i++)
		pixels[i] = 0xff000000u | colour;
	munmap(pixels, size);
	struct wl_shm_pool *pool = wl_shm_create_pool(h->shm, fd, (int)size);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(
		pool, 0, w->width, w->height, w->width * 4,
		WL_SHM_FORMAT_ARGB8888);

	wl_shm_pool_destroy(pool);
	close(fd);
	wl_surface_attach(w->surface, buffer, 0, 0);
	wl_surface_damage_buffer(w->surface, 0, 0, w->width, w->height);
	if (w->buffer)
		wl_buffer_destroy(w->buffer);
	w->buffer = buffer;
	harness_wait_frame(h, w->surface);
}


static uint32_t
pixel_at(struct harness *h, int x, int y)
{
	int width, height;
	uint32_t *pixels = harness_capture(h, &width, &height);

	CHECK(pixels && x < width && y < height, "cannot capture");
	uint32_t p = pixels[y * width + x] & 0xffffff;
	free(pixels);
	return p;
}

static void
check_dialog_on_top(struct harness *h, struct harness_window *dialog,
		    const char *effect, const char *when)
{
	const struct harness_window_info *info = harness_window_info(dialog);
	int x = info->x + info->width / 2, y = info->y + info->height / 2;
	uint32_t p = pixel_at(h, x, y);

	CHECK(p == DIALOG_COLOUR,
	      "%s, %s: the dialog's middle %d,%d shows 0x%06x, not the dialog",
	      effect, when, x, y, p);
}

static void
run(struct harness *h, struct harness_window *parent,
    struct harness_window *dialog, const char *effect)
{
	harness_set_setting(h, "org.mate.polo.effects", "minimize-animation",
			    effect);
	check_dialog_on_top(h, dialog, effect, "before");
	zwlr_foreign_toplevel_handle_v1_set_minimized(handles[0]);
	harness_roundtrip(h);
	pause_ms(h, 900);
	zwlr_foreign_toplevel_handle_v1_unset_minimized(handles[0]);
	harness_roundtrip(h);
	pause_ms(h, 900);
	check_dialog_on_top(h, dialog, effect, "after restoring");
}

int
main(int argc, char **argv)
{
	setenv("POLO_TEST_RENDERER", "--renderer=gl", 1);
	struct harness *h = harness_start(argc, argv);

	harness_set_setting(h, "org.mate.polo.effects",
			    "squeezimize-duration-ms", "uint32 600");
	harness_set_setting(h, "org.mate.polo.effects", "magic-lamp-duration-ms",
			    "uint32 600");
	harness_move_pointer(h, 1000, 740);
	struct harness_window *parent =
		harness_window_create(h, 600, 400, "gimp");
	paint(h, parent, WINDOW_COLOUR);

	struct wl_registry *registry = wl_display_get_registry(h->display);

	wl_registry_add_listener(registry, &registry_listener, NULL);
	harness_roundtrip(h);
	harness_roundtrip(h);
	CHECK(manager && n_handles == 1, "no task-bar handle for the parent");

	struct harness_window *dialog =
		harness_window_create(h, 200, 100, "discard changes");
	xdg_toplevel_set_parent(dialog->xdg_toplevel, parent->xdg_toplevel);
	paint(h, dialog, DIALOG_COLOUR);
	harness_roundtrip(h);

	run(h, parent, dialog, "'none'");
	run(h, parent, dialog, "'squeezimize'");
	run(h, parent, dialog, "'magic-lamp'");
	run(h, parent, dialog, "'fade'");
	run(h, parent, dialog, "'zoom'");

	for (int i = 0; i < n_handles; i++)
		zwlr_foreign_toplevel_handle_v1_destroy(handles[i]);
	zwlr_foreign_toplevel_manager_v1_destroy(manager);
	wl_registry_destroy(registry);
	harness_window_destroy(dialog);
	harness_window_destroy(parent);
	CHECK(harness_stop(h) == 0, "polo did not stop cleanly");
	return 0;
}
