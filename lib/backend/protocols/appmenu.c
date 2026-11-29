/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <libweston/libweston.h>

#include "kde-appmenu-server-protocol.h"
#include "mate-appmenu-v1-server-protocol.h"
#include "protocol-util.h"

#define KDE_APPMENU_VERSION 1
#define MATE_APPMENU_VERSION 1

struct kde_appmenu {
	struct wl_list link;
	PoloBackendServer *server;
	struct polo_surface_ref surface;
	char *service_name;
	char *object_path;
};

static void
kde_appmenu_changed(struct kde_appmenu *menu)
{
	PoloBackendToplevel *toplevel =
		polo_backend_toplevel_from_surface(menu->surface.surface);

	if (toplevel)
		polo_backend_toplevel_appmenu_changed(toplevel);
}

static void
kde_appmenu_set_address(struct wl_client *client, struct wl_resource *resource,
			const char *service_name, const char *object_path)
{
	struct kde_appmenu *menu = wl_resource_get_user_data(resource);

	if (g_strcmp0(menu->service_name, service_name) == 0 &&
	    g_strcmp0(menu->object_path, object_path) == 0)
		return;
	g_free(menu->service_name);
	g_free(menu->object_path);
	menu->service_name = g_strdup(service_name);
	menu->object_path = g_strdup(object_path);
	kde_appmenu_changed(menu);
}

static const struct org_kde_kwin_appmenu_interface kde_appmenu_impl = {
	.set_address = kde_appmenu_set_address,
	.release = polo_protocol_destroy,
};

static void
kde_appmenu_destroyed(struct wl_resource *resource)
{
	struct kde_appmenu *menu = wl_resource_get_user_data(resource);

	wl_list_remove(&menu->link);
	g_clear_pointer(&menu->service_name, g_free);
	g_clear_pointer(&menu->object_path, g_free);
	kde_appmenu_changed(menu);
	polo_surface_ref_clear(&menu->surface);
	g_free(menu);
}

static void
kde_appmenu_manager_create(struct wl_client *client,
			   struct wl_resource *resource, uint32_t id,
			   struct wl_resource *surface_resource)
{
	PoloBackendServer *server = wl_resource_get_user_data(resource);
	struct kde_appmenu *menu = g_new0(struct kde_appmenu, 1);

	if (!polo_protocol_child_new(resource, &org_kde_kwin_appmenu_interface,
				     id, &kde_appmenu_impl, menu,
				     kde_appmenu_destroyed)) {
		g_free(menu);
		return;
	}
	menu->server = server;
	polo_surface_ref_set(&menu->surface,
			     wl_resource_get_user_data(surface_resource), NULL);
	wl_list_insert(server->kde_appmenus.prev, &menu->link);
}

static const struct org_kde_kwin_appmenu_manager_interface kde_manager_impl = {
	.create = kde_appmenu_manager_create,
};

POLO_PROTOCOL_BIND(kde_manager_bind, &org_kde_kwin_appmenu_manager_interface,
		   KDE_APPMENU_VERSION, &kde_manager_impl)

gboolean
polo_backend_appmenu_find(PoloBackendServer *server,
			  struct weston_surface *surface,
			  const char **service_name, const char **object_path)
{
	struct kde_appmenu *menu, *found = NULL;

	*service_name = NULL;
	*object_path = NULL;
	if (!surface)
		return FALSE;
	wl_list_for_each(menu, &server->kde_appmenus,
			 link) if (menu->surface.surface == surface &&
				   menu->service_name) found = menu;
	if (!found)
		return FALSE;
	*service_name = found->service_name;
	*object_path = found->object_path;
	return TRUE;
}

static void
mate_send_state(PoloBackendServer *server, struct wl_resource *resource)
{
	if (!server->active_appmenu.set) {
		mate_appmenu_manager_v1_send_no_active_window(resource);
		return;
	}
	mate_appmenu_manager_v1_send_active_window(
		resource, server->active_appmenu.app_id,
		server->active_appmenu.title, server->active_appmenu.pid,
		server->active_appmenu.service_name,
		server->active_appmenu.object_path);
}

static const struct mate_appmenu_manager_v1_interface mate_manager_impl = {
	.destroy = polo_protocol_destroy,
};

static void
mate_manager_destroyed(struct wl_resource *resource)
{
	wl_list_remove(wl_resource_get_link(resource));
}

static void
mate_manager_bind(struct wl_client *client, void *data, uint32_t version,
		  uint32_t id)
{
	PoloBackendServer *server = data;
	struct wl_resource *resource = polo_protocol_resource_new(
		client, &mate_appmenu_manager_v1_interface,
		MIN(version, MATE_APPMENU_VERSION), id, &mate_manager_impl,
		server, mate_manager_destroyed);

	if (!resource)
		return;
	wl_list_insert(&server->appmenu_managers,
		       wl_resource_get_link(resource));
	mate_send_state(server, resource);
}

static void
mate_broadcast(PoloBackendServer *server)
{
	struct wl_resource *resource;

	wl_resource_for_each(resource, &server->appmenu_managers)
		mate_send_state(server, resource);
}

static void
active_appmenu_clear(PoloBackendServer *server)
{
	server->active_appmenu.set = FALSE;
	server->active_appmenu.pid = 0;
	g_clear_pointer(&server->active_appmenu.app_id, g_free);
	g_clear_pointer(&server->active_appmenu.title, g_free);
	g_clear_pointer(&server->active_appmenu.service_name, g_free);
	g_clear_pointer(&server->active_appmenu.object_path, g_free);
}

void
polo_backend_server_set_active_appmenu(PoloBackendServer *server,
				       const char *app_id, const char *title,
				       guint pid, const char *service_name,
				       const char *object_path)
{
	g_return_if_fail(POLO_BACKEND_IS_SERVER(server));

	if (server->active_appmenu.set && server->active_appmenu.pid == pid &&
	    g_strcmp0(server->active_appmenu.app_id, app_id ? app_id : "") ==
		    0 &&
	    g_strcmp0(server->active_appmenu.title, title ? title : "") == 0 &&
	    g_strcmp0(server->active_appmenu.service_name, service_name) == 0 &&
	    g_strcmp0(server->active_appmenu.object_path, object_path) == 0)
		return;
	active_appmenu_clear(server);
	server->active_appmenu.set = TRUE;
	server->active_appmenu.app_id = g_strdup(app_id ? app_id : "");
	server->active_appmenu.title = g_strdup(title ? title : "");
	server->active_appmenu.pid = pid;
	server->active_appmenu.service_name = g_strdup(service_name);
	server->active_appmenu.object_path = g_strdup(object_path);
	mate_broadcast(server);
}

void
polo_backend_server_clear_active_appmenu(PoloBackendServer *server)
{
	g_return_if_fail(POLO_BACKEND_IS_SERVER(server));

	if (!server->active_appmenu.set)
		return;
	active_appmenu_clear(server);
	mate_broadcast(server);
}

gboolean
polo_backend_appmenu_init(PoloBackendServer *server, GError **error)
{
	(void)error;
	wl_list_init(&server->kde_appmenus);
	wl_list_init(&server->appmenu_managers);
	server->kde_appmenu_global = wl_global_create(
		server->display, &org_kde_kwin_appmenu_manager_interface,
		KDE_APPMENU_VERSION, server, kde_manager_bind);
	server->mate_appmenu_global = wl_global_create(
		server->display, &mate_appmenu_manager_v1_interface,
		MATE_APPMENU_VERSION, server, mate_manager_bind);
	return TRUE;
}

void
polo_backend_appmenu_fini(PoloBackendServer *server)
{
	g_clear_pointer(&server->kde_appmenu_global, wl_global_destroy);
	g_clear_pointer(&server->mate_appmenu_global, wl_global_destroy);
	active_appmenu_clear(server);
}
