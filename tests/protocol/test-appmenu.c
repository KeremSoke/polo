/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "harness.h"
#include "kde-appmenu-client-protocol.h"
#include "mate-appmenu-v1-client-protocol.h"

static struct org_kde_kwin_appmenu_manager *kde_manager;
static struct mate_appmenu_manager_v1 *mate_manager;

static struct {
	int events;
	int none_events;
	bool active;
	char app_id[64];
	char title[64];
	unsigned pid;
	char service[64];
	char path[64];
	bool has_menu;
} seen;

static void
global(void *data, struct wl_registry *registry, uint32_t name,
       const char *interface, uint32_t version)
{
	if (strcmp(interface, org_kde_kwin_appmenu_manager_interface.name) == 0)
		kde_manager = wl_registry_bind(
			registry, name, &org_kde_kwin_appmenu_manager_interface, 1);
	else if (strcmp(interface, mate_appmenu_manager_v1_interface.name) == 0)
		mate_manager = wl_registry_bind(
			registry, name, &mate_appmenu_manager_v1_interface, 1);
}

static void
global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
}

static const struct wl_registry_listener registry_listener = { global,
							       global_remove };

static void
active_window(void *data, struct mate_appmenu_manager_v1 *manager,
	      const char *app_id, const char *title, uint32_t pid,
	      const char *service_name, const char *object_path)
{
	seen.events++;
	seen.active = true;
	snprintf(seen.app_id, sizeof seen.app_id, "%s", app_id);
	snprintf(seen.title, sizeof seen.title, "%s", title);
	seen.pid = pid;
	seen.has_menu = service_name != NULL;
	snprintf(seen.service, sizeof seen.service, "%s",
		 service_name ? service_name : "");
	snprintf(seen.path, sizeof seen.path, "%s", object_path ? object_path : "");
}

static void
no_active_window(void *data, struct mate_appmenu_manager_v1 *manager)
{
	seen.events++;
	seen.none_events++;
	seen.active = false;
	seen.has_menu = false;
}

static const struct mate_appmenu_manager_v1_listener manager_listener = {
	active_window,
	no_active_window,
};

static struct harness_window *
open_app(struct harness *h, const char *app_id, const char *title)
{
	struct harness_window *w = harness_window_create(h, 300, 200, title);

	xdg_toplevel_set_app_id(w->xdg_toplevel, app_id);
	harness_wait_frame(h, w->surface);
	harness_roundtrip(h);
	return w;
}

int
main(int argc, char **argv)
{
	struct harness *h = harness_start(argc, argv);
	struct wl_registry *registry = wl_display_get_registry(h->display);
	struct harness_window *first, *second;
	struct org_kde_kwin_appmenu *menu;
	int nones;

	wl_registry_add_listener(registry, &registry_listener, NULL);
	harness_roundtrip(h);
	CHECK(kde_manager && mate_manager, "appmenu globals not advertised");
	mate_appmenu_manager_v1_add_listener(mate_manager, &manager_listener,
					     NULL);
	harness_roundtrip(h);
	CHECK(seen.events == 1 && !seen.active,
	      "no state on bind with no window (%d events)", seen.events);

	first = open_app(h, "org.test.First", "first");
	CHECK(seen.active && strcmp(seen.app_id, "org.test.First") == 0 &&
		      strcmp(seen.title, "first") == 0 && !seen.has_menu,
	      "focused window without a menu: active %d app %s menu %d",
	      seen.active, seen.app_id, seen.has_menu);
	CHECK(seen.pid != 0, "no pid for a Wayland window");

	menu = org_kde_kwin_appmenu_manager_create(kde_manager, first->surface);
	org_kde_kwin_appmenu_set_address(menu, ":1.42", "/MenuBar/1");
	harness_roundtrip(h);
	CHECK(seen.has_menu && strcmp(seen.service, ":1.42") == 0 &&
		      strcmp(seen.path, "/MenuBar/1") == 0,
	      "menu address not sent: %s %s", seen.service, seen.path);

	second = open_app(h, "org.test.Second", "second");
	CHECK(strcmp(seen.app_id, "org.test.Second") == 0 && !seen.has_menu,
	      "second window: app %s menu %d", seen.app_id, seen.has_menu);

	nones = seen.none_events;
	harness_window_destroy(second);
	harness_roundtrip(h);
	harness_roundtrip(h);
	CHECK(seen.none_events == nones,
	      "no active window sent while focus moved to the first window");
	CHECK(strcmp(seen.app_id, "org.test.First") == 0 && seen.has_menu &&
		      strcmp(seen.path, "/MenuBar/1") == 0,
	      "back on the first window: app %s path %s", seen.app_id,
	      seen.path);

	org_kde_kwin_appmenu_set_address(menu, ":1.42", "/MenuBar/2");
	harness_roundtrip(h);
	CHECK(strcmp(seen.path, "/MenuBar/2") == 0, "new path not sent: %s",
	      seen.path);

	xdg_toplevel_set_title(first->xdg_toplevel, "first renamed");
	wl_surface_commit(first->surface);
	harness_roundtrip(h);
	harness_roundtrip(h);
	CHECK(strcmp(seen.title, "first renamed") == 0, "title not sent: %s",
	      seen.title);

	xdg_toplevel_set_title(first->xdg_toplevel, "bad\xff\xfe");
	xdg_toplevel_set_app_id(first->xdg_toplevel, "org.test.\xff");
	wl_surface_commit(first->surface);
	harness_roundtrip(h);
	harness_roundtrip(h);
	CHECK(strcmp(seen.title, "bad\xef\xbf\xbd\xef\xbf\xbd") == 0 &&
		      strcmp(seen.app_id, "org.test.\xef\xbf\xbd") == 0,
	      "invalid UTF-8 sent as is: title %s app %s", seen.title,
	      seen.app_id);

	org_kde_kwin_appmenu_release(menu);
	harness_roundtrip(h);
	CHECK(!seen.has_menu, "released menu still sent");

	harness_window_destroy(first);
	for (int i = 0; i < 50 && seen.active; i++)
		harness_roundtrip(h);
	CHECK(!seen.active, "a window is still active after closing both");

	mate_appmenu_manager_v1_destroy(mate_manager);
	org_kde_kwin_appmenu_manager_destroy(kde_manager);
	wl_registry_destroy(registry);
	CHECK(harness_stop(h) == 0, "polo did not stop cleanly");
	return 0;
}
