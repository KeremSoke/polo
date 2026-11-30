/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>

#include <libweston/libweston.h>

#include "polo-backend-private.h"
#include "mate-session-manager-v1-server-protocol.h"

#define SESSION_MANAGER_VERSION 1

struct _PoloBackendSessionManager {
	GObject parent_instance;

	PoloBackendServer *server;
	struct wl_global *global;
	struct wl_resource *resource;
	gboolean phase_set;
	guint phase;
};

struct _PoloBackendSessionComponent {
	GObject parent_instance;

	struct wl_resource *resource;
	char *desktop_id;
	char *desktop_path;
	GPtrArray *argv;
	GPtrArray *environment;
	GPtrArray *unset;
	char *working_directory;
	guint flags;
	gboolean started;
};

enum {
	MANAGER_SIGNAL_BOUND,
	MANAGER_SIGNAL_UNBOUND,
	MANAGER_SIGNAL_COMPONENT,
	MANAGER_SIGNAL_PHASE,
	MANAGER_SIGNAL_END_SESSION,
	MANAGER_N_SIGNALS,
};

enum {
	COMPONENT_SIGNAL_START,
	COMPONENT_SIGNAL_TERMINATE,
	COMPONENT_SIGNAL_DESTROYED,
	COMPONENT_N_SIGNALS,
};

static guint manager_signals[MANAGER_N_SIGNALS];
static guint component_signals[COMPONENT_N_SIGNALS];

G_DEFINE_FINAL_TYPE(PoloBackendSessionManager, polo_backend_session_manager,
		    G_TYPE_OBJECT)
G_DEFINE_FINAL_TYPE(PoloBackendSessionComponent, polo_backend_session_component,
		    G_TYPE_OBJECT)

static gboolean
component_describable(PoloBackendSessionComponent *self)
{
	if (!self->started)
		return TRUE;
	wl_resource_post_error(self->resource,
			       MATE_SESSION_COMPONENT_V1_ERROR_ALREADY_STARTED,
			       "the component was already started");
	return FALSE;
}

static void
component_set_desktop_entry(struct wl_client *client,
			    struct wl_resource *resource,
			    const char *desktop_id, const char *path)
{
	PoloBackendSessionComponent *self = wl_resource_get_user_data(resource);

	if (!component_describable(self))
		return;
	g_free(self->desktop_id);
	g_free(self->desktop_path);
	self->desktop_id = g_strdup(desktop_id);
	self->desktop_path = g_strdup(path);
}

static void
component_add_argument(struct wl_client *client, struct wl_resource *resource,
		       const char *argument)
{
	PoloBackendSessionComponent *self = wl_resource_get_user_data(resource);

	if (!component_describable(self))
		return;
	g_ptr_array_insert(self->argv, (gint)self->argv->len - 1,
			   g_strdup(argument));
}

static void
component_set_environment(struct wl_client *client,
			  struct wl_resource *resource, const char *name,
			  const char *value)
{
	PoloBackendSessionComponent *self = wl_resource_get_user_data(resource);

	if (!component_describable(self))
		return;
	g_ptr_array_insert(self->environment, (gint)self->environment->len - 1,
			   g_strdup_printf("%s=%s", name, value));
}

static void
component_unset_environment(struct wl_client *client,
			    struct wl_resource *resource, const char *name)
{
	PoloBackendSessionComponent *self = wl_resource_get_user_data(resource);

	if (!component_describable(self))
		return;
	g_ptr_array_insert(self->unset, (gint)self->unset->len - 1,
			   g_strdup(name));
}

static void
component_set_working_directory(struct wl_client *client,
				struct wl_resource *resource, const char *path)
{
	PoloBackendSessionComponent *self = wl_resource_get_user_data(resource);

	if (!component_describable(self))
		return;
	g_free(self->working_directory);
	self->working_directory = g_strdup(path);
}

static void
component_set_flags(struct wl_client *client, struct wl_resource *resource,
		    uint32_t flags)
{
	PoloBackendSessionComponent *self = wl_resource_get_user_data(resource);

	if (!component_describable(self))
		return;
	self->flags = flags;
}

static void
component_start(struct wl_client *client, struct wl_resource *resource)
{
	PoloBackendSessionComponent *self = wl_resource_get_user_data(resource);

	if (!component_describable(self))
		return;
	if (self->argv->len < 2) {
		wl_resource_post_error(
			resource, MATE_SESSION_COMPONENT_V1_ERROR_NO_COMMAND,
			"start without a command line");
		return;
	}
	self->started = TRUE;
	g_signal_emit(self, component_signals[COMPONENT_SIGNAL_START], 0);
}

static void
component_terminate(struct wl_client *client, struct wl_resource *resource,
		    uint32_t signal)
{
	PoloBackendSessionComponent *self = wl_resource_get_user_data(resource);

	if (!self->started) {
		wl_resource_post_error(
			resource, MATE_SESSION_COMPONENT_V1_ERROR_NOT_STARTED,
			"terminate before start");
		return;
	}
	g_signal_emit(self, component_signals[COMPONENT_SIGNAL_TERMINATE], 0,
		      signal);
}

static void
component_destroy(struct wl_client *client, struct wl_resource *resource)
{
	wl_resource_destroy(resource);
}

static const struct mate_session_component_v1_interface component_impl = {
	.set_desktop_entry = component_set_desktop_entry,
	.add_argument = component_add_argument,
	.set_environment = component_set_environment,
	.unset_environment = component_unset_environment,
	.set_working_directory = component_set_working_directory,
	.set_flags = component_set_flags,
	.start = component_start,
	.terminate = component_terminate,
	.destroy = component_destroy,
};

static void
component_resource_destroyed(struct wl_resource *resource)
{
	PoloBackendSessionComponent *self = wl_resource_get_user_data(resource);

	self->resource = NULL;
	g_signal_emit(self, component_signals[COMPONENT_SIGNAL_DESTROYED], 0);
	g_object_unref(self);
}

static void
manager_create_component(struct wl_client *client, struct wl_resource *resource,
			 uint32_t id)
{
	PoloBackendSessionManager *self = wl_resource_get_user_data(resource);
	PoloBackendSessionComponent *component;
	struct wl_resource *component_resource;

	component_resource =
		wl_resource_create(client, &mate_session_component_v1_interface,
				   wl_resource_get_version(resource), id);
	if (!component_resource) {
		wl_client_post_no_memory(client);
		return;
	}
	component = g_object_new(POLO_BACKEND_TYPE_SESSION_COMPONENT, NULL);
	component->resource = component_resource;
	wl_resource_set_implementation(component_resource, &component_impl,
				       component, component_resource_destroyed);
	if (self)
		g_signal_emit(self, manager_signals[MANAGER_SIGNAL_COMPONENT],
			      0, component);
}

static void
manager_set_phase(struct wl_client *client, struct wl_resource *resource,
		  uint32_t phase)
{
	PoloBackendSessionManager *self = wl_resource_get_user_data(resource);

	if (!self)
		return;
	if (phase > MATE_SESSION_MANAGER_V1_PHASE_EXIT ||
	    (self->phase_set && phase < self->phase)) {
		wl_resource_post_error(
			resource, MATE_SESSION_MANAGER_V1_ERROR_INVALID_PHASE,
			"phase %u after phase %u", phase, self->phase);
		return;
	}
	self->phase_set = TRUE;
	self->phase = phase;
	g_signal_emit(self, manager_signals[MANAGER_SIGNAL_PHASE], 0, phase);
}

static void
manager_end_session(struct wl_client *client, struct wl_resource *resource)
{
	PoloBackendSessionManager *self = wl_resource_get_user_data(resource);

	if (self)
		g_signal_emit(self, manager_signals[MANAGER_SIGNAL_END_SESSION],
			      0);
}

static void
manager_destroy(struct wl_client *client, struct wl_resource *resource)
{
	wl_resource_destroy(resource);
}

static const struct mate_session_manager_v1_interface manager_impl = {
	.create_component = manager_create_component,
	.set_phase = manager_set_phase,
	.end_session = manager_end_session,
	.destroy = manager_destroy,
};

static void
manager_resource_destroyed(struct wl_resource *resource)
{
	PoloBackendSessionManager *self = wl_resource_get_user_data(resource);

	if (!self || self->resource != resource)
		return;
	self->resource = NULL;
	g_signal_emit(self, manager_signals[MANAGER_SIGNAL_UNBOUND], 0);
}

static void
bind_session_manager(struct wl_client *client, void *data, uint32_t version,
		     uint32_t id)
{
	PoloBackendSessionManager *self = data;
	struct wl_resource *resource;

	resource = wl_resource_create(
		client, &mate_session_manager_v1_interface, (int)version, id);
	if (!resource) {
		wl_client_post_no_memory(client);
		return;
	}
	if (self->resource) {
		wl_resource_set_implementation(resource, &manager_impl, NULL,
					       NULL);
		wl_resource_post_error(
			resource, MATE_SESSION_MANAGER_V1_ERROR_ALREADY_BOUND,
			"mate_session_manager_v1 is already bound");
		return;
	}
	wl_resource_set_implementation(resource, &manager_impl, self,
				       manager_resource_destroyed);
	self->resource = resource;
	self->phase_set = FALSE;
	self->phase = 0;
	g_signal_emit(self, manager_signals[MANAGER_SIGNAL_BOUND], 0,
		      polo_backend_server_get_client(self->server, client));
}

gboolean
polo_backend_session_manager_global_init(PoloBackendServer *server,
					 GError **error)
{
	PoloBackendSessionManager *self =
		g_object_new(POLO_BACKEND_TYPE_SESSION_MANAGER, NULL);

	self->server = server;
	self->global = wl_global_create(
		server->display, &mate_session_manager_v1_interface,
		SESSION_MANAGER_VERSION, self, bind_session_manager);
	if (!self->global) {
		g_object_unref(self);
		g_set_error(error, POLO_BACKEND_ERROR,
			    POLO_BACKEND_ERROR_FAILED,
			    "cannot create the mate_session_manager_v1 global");
		return FALSE;
	}
	server->session_manager = self;
	return TRUE;
}

void
polo_backend_session_manager_global_fini(PoloBackendServer *server)
{
	PoloBackendSessionManager *self = server->session_manager;

	if (!self)
		return;
	if (self->resource) {
		wl_resource_set_user_data(self->resource, NULL);
		wl_resource_set_destructor(self->resource, NULL);
		self->resource = NULL;
	}
	wl_global_destroy(self->global);
	server->session_manager = NULL;
	g_object_unref(self);
}

PoloBackendSessionManager *
polo_backend_server_get_session_manager(PoloBackendServer *server)
{
	g_return_val_if_fail(POLO_BACKEND_IS_SERVER(server), NULL);
	return server->session_manager;
}

gboolean
polo_backend_session_manager_is_bound(PoloBackendSessionManager *self)
{
	g_return_val_if_fail(POLO_BACKEND_IS_SESSION_MANAGER(self), FALSE);
	return self->resource != NULL;
}

void
polo_backend_session_manager_send_capabilities(PoloBackendSessionManager *self,
					       guint capabilities)
{
	g_return_if_fail(POLO_BACKEND_IS_SESSION_MANAGER(self));
	if (self->resource)
		mate_session_manager_v1_send_capabilities(self->resource,
							  capabilities);
}

void
polo_backend_session_manager_send_ready(PoloBackendSessionManager *self)
{
	g_return_if_fail(POLO_BACKEND_IS_SESSION_MANAGER(self));
	if (self->resource)
		mate_session_manager_v1_send_compositor_ready(self->resource);
}

void
polo_backend_session_manager_send_x11_ready(PoloBackendSessionManager *self,
					    const char *display)
{
	g_return_if_fail(POLO_BACKEND_IS_SESSION_MANAGER(self));
	if (self->resource)
		mate_session_manager_v1_send_x11_ready(self->resource, display);
}

void
polo_backend_session_manager_send_x11_unavailable(
	PoloBackendSessionManager *self, guint reason)
{
	g_return_if_fail(POLO_BACKEND_IS_SESSION_MANAGER(self));
	if (self->resource)
		mate_session_manager_v1_send_x11_unavailable(self->resource,
							     reason);
}

void
polo_backend_session_manager_send_action(PoloBackendSessionManager *self,
					 guint action, guint mode)
{
	g_return_if_fail(POLO_BACKEND_IS_SESSION_MANAGER(self));
	if (self->resource)
		mate_session_manager_v1_send_action_requested(self->resource,
							      action, mode);
}

void
polo_backend_session_manager_send_ending(PoloBackendSessionManager *self)
{
	g_return_if_fail(POLO_BACKEND_IS_SESSION_MANAGER(self));
	if (self->resource) {
		mate_session_manager_v1_send_ending(self->resource);
		wl_client_flush(wl_resource_get_client(self->resource));
	}
}

static void
polo_backend_session_manager_class_init(PoloBackendSessionManagerClass *klass)
{
	manager_signals[MANAGER_SIGNAL_BOUND] = g_signal_new(
		"bound", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
		NULL, NULL, G_TYPE_NONE, 1, POLO_BACKEND_TYPE_CLIENT);
	manager_signals[MANAGER_SIGNAL_UNBOUND] = g_signal_new(
		"unbound", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
		NULL, NULL, G_TYPE_NONE, 0);
	manager_signals[MANAGER_SIGNAL_COMPONENT] = g_signal_new(
		"component", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
		NULL, NULL, NULL, G_TYPE_NONE, 1,
		POLO_BACKEND_TYPE_SESSION_COMPONENT);
	manager_signals[MANAGER_SIGNAL_PHASE] = g_signal_new(
		"phase", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
		NULL, NULL, G_TYPE_NONE, 1, G_TYPE_UINT);
	manager_signals[MANAGER_SIGNAL_END_SESSION] = g_signal_new(
		"end-session", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
		NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
polo_backend_session_manager_init(PoloBackendSessionManager *self)
{
}

const char *
polo_backend_session_component_get_desktop_id(PoloBackendSessionComponent *self)
{
	g_return_val_if_fail(POLO_BACKEND_IS_SESSION_COMPONENT(self), NULL);
	return self->desktop_id;
}

const char *
polo_backend_session_component_get_desktop_path(
	PoloBackendSessionComponent *self)
{
	g_return_val_if_fail(POLO_BACKEND_IS_SESSION_COMPONENT(self), NULL);
	return self->desktop_path;
}

const char *const *
polo_backend_session_component_get_argv(PoloBackendSessionComponent *self)
{
	g_return_val_if_fail(POLO_BACKEND_IS_SESSION_COMPONENT(self), NULL);
	return (const char *const *)self->argv->pdata;
}

const char *const *
polo_backend_session_component_get_environment(
	PoloBackendSessionComponent *self)
{
	g_return_val_if_fail(POLO_BACKEND_IS_SESSION_COMPONENT(self), NULL);
	return (const char *const *)self->environment->pdata;
}

const char *const *
polo_backend_session_component_get_unset_environment(
	PoloBackendSessionComponent *self)
{
	g_return_val_if_fail(POLO_BACKEND_IS_SESSION_COMPONENT(self), NULL);
	return (const char *const *)self->unset->pdata;
}

const char *
polo_backend_session_component_get_working_directory(
	PoloBackendSessionComponent *self)
{
	g_return_val_if_fail(POLO_BACKEND_IS_SESSION_COMPONENT(self), NULL);
	return self->working_directory;
}

guint
polo_backend_session_component_get_flags(PoloBackendSessionComponent *self)
{
	g_return_val_if_fail(POLO_BACKEND_IS_SESSION_COMPONENT(self), 0);
	return self->flags;
}

gboolean
polo_backend_session_component_is_alive(PoloBackendSessionComponent *self)
{
	g_return_val_if_fail(POLO_BACKEND_IS_SESSION_COMPONENT(self), FALSE);
	return self->resource != NULL;
}

void
polo_backend_session_component_send_started(PoloBackendSessionComponent *self,
					    guint pid, guint trust,
					    const char *reason)
{
	g_return_if_fail(POLO_BACKEND_IS_SESSION_COMPONENT(self));
	if (self->resource)
		mate_session_component_v1_send_started(
			self->resource, pid, trust, reason ? reason : "");
}

void
polo_backend_session_component_send_failed(PoloBackendSessionComponent *self,
					   guint failure, const char *message)
{
	g_return_if_fail(POLO_BACKEND_IS_SESSION_COMPONENT(self));
	if (self->resource)
		mate_session_component_v1_send_failed(self->resource, failure,
						      message ? message : "");
}

void
polo_backend_session_component_send_connected(PoloBackendSessionComponent *self)
{
	g_return_if_fail(POLO_BACKEND_IS_SESSION_COMPONENT(self));
	if (self->resource)
		mate_session_component_v1_send_connected(self->resource);
}

void
polo_backend_session_component_send_mapped(PoloBackendSessionComponent *self)
{
	g_return_if_fail(POLO_BACKEND_IS_SESSION_COMPONENT(self));
	if (self->resource)
		mate_session_component_v1_send_mapped(self->resource);
}

void
polo_backend_session_component_send_exited(PoloBackendSessionComponent *self,
					   int status)
{
	g_return_if_fail(POLO_BACKEND_IS_SESSION_COMPONENT(self));
	if (self->resource)
		mate_session_component_v1_send_exited(self->resource, status);
}

void
polo_backend_session_component_send_killed(PoloBackendSessionComponent *self,
					   int signal)
{
	g_return_if_fail(POLO_BACKEND_IS_SESSION_COMPONENT(self));
	if (self->resource)
		mate_session_component_v1_send_killed(self->resource, signal);
}

static void
polo_backend_session_component_finalize(GObject *object)
{
	PoloBackendSessionComponent *self =
		POLO_BACKEND_SESSION_COMPONENT(object);

	g_free(self->desktop_id);
	g_free(self->desktop_path);
	g_free(self->working_directory);
	g_ptr_array_unref(self->argv);
	g_ptr_array_unref(self->environment);
	g_ptr_array_unref(self->unset);
	G_OBJECT_CLASS(polo_backend_session_component_parent_class)
		->finalize(object);
}

static void
polo_backend_session_component_class_init(
	PoloBackendSessionComponentClass *klass)
{
	G_OBJECT_CLASS(klass)->finalize =
		polo_backend_session_component_finalize;
	component_signals[COMPONENT_SIGNAL_START] = g_signal_new(
		"start", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
		NULL, NULL, G_TYPE_NONE, 0);
	component_signals[COMPONENT_SIGNAL_TERMINATE] = g_signal_new(
		"terminate", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
		NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_UINT);
	component_signals[COMPONENT_SIGNAL_DESTROYED] = g_signal_new(
		"destroyed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
		NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
polo_backend_session_component_init(PoloBackendSessionComponent *self)
{
	self->argv = g_ptr_array_new_with_free_func(g_free);
	g_ptr_array_add(self->argv, NULL);
	self->environment = g_ptr_array_new_with_free_func(g_free);
	g_ptr_array_add(self->environment, NULL);
	self->unset = g_ptr_array_new_with_free_func(g_free);
	g_ptr_array_add(self->unset, NULL);
}
