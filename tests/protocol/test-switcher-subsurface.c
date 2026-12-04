/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * argv[2]: fake-shell-ui, argv[3]: "gl" for the GL renderer. A window that
 * draws its content in a subsurface over an empty main surface, as Firefox does
 * on Wayland, gets a switcher thumbnail that shows that content.
 */
#include <errno.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "harness.h"

static char log_path[300];
static struct wl_subcompositor *subcompositor;

static void
global(void *data, struct wl_registry *registry, uint32_t name,
       const char *interface, uint32_t version)
{
	if (strcmp(interface, wl_subcompositor_interface.name) == 0)
		subcompositor = wl_registry_bind(
			registry, name, &wl_subcompositor_interface, 1);
}

static void
global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
}

static const struct wl_registry_listener registry_listener = { global,
							       global_remove };

static void
pause_ms(int ms)
{
	struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };

	nanosleep(&ts, NULL);
}

static bool
logged_prefix(const char *prefix, char *line, size_t size)
{
	FILE *log = fopen(log_path, "r");
	char buf[512];
	bool found = false;

	CHECK(log, "cannot read %s", log_path);
	while (!found && fgets(buf, sizeof buf, log)) {
		buf[strcspn(buf, "\n")] = '\0';
		if (strncmp(buf, prefix, strlen(prefix)) == 0) {
			snprintf(line, size, "%s", buf);
			found = true;
		}
	}
	fclose(log);
	return found;
}

int
main(int argc, char **argv)
{
	struct harness *h;
	struct harness_window *other, *firefox;
	char line[512];
	int fd;

	CHECK(argc >= 3, "usage: %s POLO FAKE-SHELL-UI", argv[0]);
	snprintf(log_path, sizeof log_path, "%s/polo-switcher-sub-XXXXXX",
		 getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
	fd = mkstemp(log_path);
	CHECK(fd >= 0, "mkstemp: %s", strerror(errno));
	close(fd);
	setenv("FAKE_SHELL_UI_LOG", log_path, 1);
	setenv("POLO_SHELL_UI", argv[2], 1);
	if (argc >= 4 && strcmp(argv[3], "gl") == 0)
		setenv("POLO_TEST_RENDERER", "--renderer=gl", 1);

	h = harness_start(argc, argv);
	for (int i = 0; i < 300 && h->shell_ui_binds == 0; i++) {
		harness_roundtrip(h);
		pause_ms(10);
	}
	CHECK(h->shell_ui_binds == 1, "fake-shell-ui did not bind");

	struct wl_registry *registry = wl_display_get_registry(h->display);

	wl_registry_add_listener(registry, &registry_listener, NULL);
	harness_roundtrip(h);
	CHECK(subcompositor, "no wl_subcompositor");

	firefox = harness_window_create(h, 400, 300, "firefox");
	struct wl_buffer *clear =
		harness_buffer_create_colour(h->shm, 400, 300, 0x00000000);

	wl_surface_attach(firefox->surface, clear, 0, 0);
	wl_surface_damage_buffer(firefox->surface, 0, 0, 400, 300);

	struct wl_surface *content =
		wl_compositor_create_surface(h->compositor);
	struct wl_subsurface *sub = wl_subcompositor_get_subsurface(
		subcompositor, content, firefox->surface);
	struct wl_buffer *red =
		harness_buffer_create_colour(h->shm, 400, 300, 0xffff0000);

	wl_subsurface_set_position(sub, 0, 0);
	wl_surface_attach(content, red, 0, 0);
	wl_surface_damage_buffer(content, 0, 0, 400, 300);
	wl_surface_commit(content);
	wl_surface_commit(firefox->surface);
	harness_wait_frame(h, firefox->surface);

	other = harness_window_create(h, 200, 100, "other");
	CHECK(harness_window_info(other)->focused, "other is not focused");

	harness_key(h, KEY_LEFTALT, true);
	harness_key(h, KEY_TAB, true);
	harness_key(h, KEY_TAB, false);
	for (int i = 0; i < 300 &&
	     !logged_prefix("switcher_thumbnail_centre 2 ", line, sizeof line);
	     i++) {
		harness_roundtrip(h);
		pause_ms(10);
	}
	harness_key(h, KEY_LEFTALT, false);
	CHECK(logged_prefix("switcher_thumbnail_centre 2 ", line, sizeof line),
	      "no thumbnail for the window with a subsurface");
	CHECK(strcmp(line, "switcher_thumbnail_centre 2 ffff0000") == 0,
	      "the thumbnail misses the subsurface: %s", line);

	unlink(log_path);
	wl_subsurface_destroy(sub);
	wl_surface_destroy(content);
	harness_window_destroy(other);
	harness_window_destroy(firefox);
	wl_buffer_destroy(red);
	wl_buffer_destroy(clear);
	wl_subcompositor_destroy(subcompositor);
	wl_registry_destroy(registry);
	harness_roundtrip(h);
	CHECK(harness_stop(h) == 0, "polo did not stop cleanly");
	return 0;
}
