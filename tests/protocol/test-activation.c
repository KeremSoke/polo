/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * xdg_activation_v1 against headless Polo: a token minted with the serial
 * of a click raises and focuses another window; one minted without input
 * only marks the window as demanding attention; a token works once. A new
 * window activated with the serial of a click on a, after a key press and
 * with the pointer gone from a, takes the focus: the token has the click's
 * time.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <linux/input.h>

#include "harness.h"
#include "xdg-activation-v1-client-protocol.h"

#define STATE_DEMANDS_ATTENTION (1u << 10)

static struct xdg_activation_v1 *activation;

static void
registry_global(void *data, struct wl_registry *registry, uint32_t name,
		const char *interface, uint32_t version)
{
	(void)data;
	(void)version;
	if (strcmp(interface, xdg_activation_v1_interface.name) == 0)
		activation = wl_registry_bind(registry, name,
					      &xdg_activation_v1_interface, 1);
}

static void
registry_global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
	(void)data;
	(void)registry;
	(void)name;
}

static const struct wl_registry_listener registry_listener = {
	registry_global,
	registry_global_remove,
};

static void
token_done(void *data, struct xdg_activation_token_v1 *token, const char *name)
{
	char **out = data;

	(void)token;
	*out = strdup(name);
}

static const struct xdg_activation_token_v1_listener token_listener = {
	token_done,
};

static void
activate_before_map(struct harness *h, struct wl_surface *surface, void *data)
{
	xdg_activation_v1_activate(activation, data, surface);
}

static char *
get_token_serial(struct harness *h, uint32_t serial, struct wl_surface *surface)
{
	struct xdg_activation_token_v1 *token;
	char *name = NULL;

	token = xdg_activation_v1_get_activation_token(activation);
	xdg_activation_token_v1_add_listener(token, &token_listener, &name);
	xdg_activation_token_v1_set_serial(token, serial, h->seat);
	xdg_activation_token_v1_set_surface(token, surface);
	xdg_activation_token_v1_commit(token);
	while (!name)
		harness_roundtrip(h);
	xdg_activation_token_v1_destroy(token);
	return name;
}

static char *
get_token(struct harness *h, bool with_serial, struct wl_surface *surface)
{
	struct xdg_activation_token_v1 *token;
	char *name = NULL;

	token = xdg_activation_v1_get_activation_token(activation);
	xdg_activation_token_v1_add_listener(token, &token_listener, &name);
	if (with_serial)
		xdg_activation_token_v1_set_serial(token, h->last_button_serial,
						   h->seat);
	if (surface)
		xdg_activation_token_v1_set_surface(token, surface);
	xdg_activation_token_v1_set_app_id(token, "test-activation");
	xdg_activation_token_v1_commit(token);
	harness_roundtrip(h);
	xdg_activation_token_v1_destroy(token);
	CHECK(name != NULL && strlen(name) > 0, "no token");
	return name;
}

static char *
launch_token(struct harness *h, const char *directory)
{
	char path[512], token[128] = "";
	FILE *file;

	snprintf(path, sizeof path, "%s/token", directory);
	harness_key(h, KEY_LEFTCTRL, true);
	harness_key(h, KEY_LEFTSHIFT, true);
	harness_key(h, KEY_K, true);
	harness_key(h, KEY_K, false);
	harness_key(h, KEY_LEFTSHIFT, false);
	harness_key(h, KEY_LEFTCTRL, false);
	harness_roundtrip(h);
	for (int i = 0; i < 200 && access(path, F_OK) != 0; i++)
		usleep(10000);
	usleep(20000);
	file = fopen(path, "r");
	CHECK(file != NULL, "the shortcut did not run: %s", strerror(errno));
	CHECK(fgets(token, sizeof token, file) != NULL, "no launch token");
	fclose(file);
	token[strcspn(token, "\n")] = '\0';
	CHECK(token[0] != '\0', "empty launch token");
	return strdup(token);
}

int
main(int argc, char **argv)
{
	char directory[] = "/tmp/polo-activation-XXXXXX";
	char script[512], action[600];
	struct harness *h;
	struct harness_window *a, *b, *c, *d, *e;
	FILE *file;
	struct wl_registry *registry;
	const struct harness_window_info *ia, *ie;
	char *token;
	int status;

	CHECK(mkdtemp(directory) != NULL, "mkdtemp: %s", strerror(errno));
	snprintf(script, sizeof script, "%s/launch", directory);
	file = fopen(script, "w");
	CHECK(file != NULL, "fopen %s: %s", script, strerror(errno));
	fprintf(file, "#!/bin/sh\nprintf '%%s\\n' \"$XDG_ACTIVATION_TOKEN\" "
		      "> %s/token.part && mv %s/token.part %s/token\n",
		directory, directory, directory);
	CHECK(fclose(file) == 0, "fclose: %s", strerror(errno));
	CHECK(chmod(script, 0700) == 0, "chmod: %s", strerror(errno));

	h = harness_start(argc, argv);
	registry = wl_display_get_registry(h->display);
	wl_registry_add_listener(registry, &registry_listener, NULL);
	harness_roundtrip(h);
	CHECK(activation != NULL, "no xdg_activation_v1");

	b = harness_window_create(h, 200, 150, "b");
	a = harness_window_create(h, 600, 400, "a");
	CHECK(h->keyboard_focus == a->surface, "a not focused after mapping");

	token = get_token_serial(h, 0, a->surface);
	h->before_map = activate_before_map;
	h->before_map_data = token;
	c = harness_window_create(h, 200, 150, "c");
	CHECK(h->keyboard_focus == c->surface,
	      "a new window of the focused client, which had no input yet, did "
	      "not take focus");
	free(token);
	harness_window_destroy(c);
	CHECK(h->keyboard_focus == a->surface, "a not focused again");

	token = get_token(h, false, a->surface);
	xdg_activation_v1_activate(activation, token, b->surface);
	harness_roundtrip(h);
	harness_wait_repaint(h);
	CHECK(h->keyboard_focus == a->surface, "worthless token stole focus");
	CHECK(harness_window_info(b)->state & STATE_DEMANDS_ATTENTION,
	      "b not demanding attention");
	CHECK(harness_window_info(a)->stack_index == 1, "b raised");
	free(token);

	ia = harness_window_info(a);
	harness_click(h, ia->x + ia->width / 2, ia->y + ia->height / 2);
	token = get_token(h, true, a->surface);
	xdg_activation_v1_activate(activation, token, b->surface);
	harness_roundtrip(h);
	harness_wait_repaint(h);
	CHECK(h->keyboard_focus == b->surface,
	      "token from a click did not focus b");
	CHECK(harness_window_info(b)->stack_index == 1, "b not raised");
	CHECK(!(harness_window_info(b)->state & STATE_DEMANDS_ATTENTION),
	      "b still demanding attention");

	harness_click(h, ia->x + 5, ia->y + 5);
	CHECK(h->keyboard_focus == a->surface, "click did not focus a");
	xdg_activation_v1_activate(activation, token, b->surface);
	harness_roundtrip(h);
	harness_wait_repaint(h);
	CHECK(h->keyboard_focus == a->surface, "a used token worked twice");
	free(token);

	harness_key(h, KEY_A, true);
	harness_key(h, KEY_A, false);
	usleep(20000);
	harness_click(h, ia->x + 5, ia->y + 5);
	harness_move_pointer(h, 1015, 760);
	CHECK(h->pointer_focus == NULL, "the pointer is still on a window");
	token = get_token(h, true, a->surface);
	h->before_map = activate_before_map;
	h->before_map_data = token;
	c = harness_window_create(h, 200, 150, "c");
	CHECK(h->keyboard_focus == c->surface,
	      "a window activated with a's click after the pointer left a did "
	      "not take focus");
	free(token);
	harness_window_destroy(c);

	snprintf(action, sizeof action, "'%s'", script);
	harness_set_setting(h, "org.mate.control-center.keybinding:"
			    "/org/mate/desktop/keybindings/custom0/",
			    "action", action);
	harness_set_setting(h, "org.mate.control-center.keybinding:"
			    "/org/mate/desktop/keybindings/custom0/",
			    "binding", "'<Control><Shift>k'");
	for (int i = 0; i < 10; i++) {
		harness_roundtrip(h);
		usleep(20000);
	}
	token = launch_token(h, directory);
	d = harness_window_create(h, 300, 200, "d");
	xdg_activation_v1_activate(activation, token, d->surface);
	harness_roundtrip(h);
	harness_wait_repaint(h);
	CHECK(h->keyboard_focus == d->surface,
	      "a window started by Polo did not take focus");
	free(token);

	usleep(20000);
	harness_click(h, harness_window_info(d)->x + 5,
		      harness_window_info(d)->y + 5);
	CHECK(h->keyboard_focus == d->surface, "click did not focus d");
	harness_move_pointer(h, 1015, 760);
	token = get_token(h, true, d->surface);
	h->before_map = activate_before_map;
	h->before_map_data = token;
	c = harness_window_create(h, 200, 150, "c");
	CHECK(h->keyboard_focus == c->surface,
	      "after a window started by Polo, a window started from a click "
	      "did not take focus");
	free(token);

	harness_click(h, ia->x + 5, ia->y + 5);
	CHECK(h->keyboard_focus == a->surface, "click did not focus a again");
	token = get_token(h, true, a->surface);
	xdg_activation_v1_activate(activation, token, b->surface);
	harness_roundtrip(h);
	harness_wait_repaint(h);
	CHECK(h->keyboard_focus == b->surface,
	      "after a window started by Polo, a click token did not focus b");
	free(token);
	harness_window_destroy(c);
	harness_window_destroy(d);

	e = harness_window_create_decorated(h, 300, 200, "e");
	ie = harness_window_info(e);
	harness_click(h, ie->x + 50, ie->y + 50);
	CHECK(h->keyboard_focus == e->surface, "click did not focus e");
	usleep(20000);
	harness_move_pointer(h, ie->x + 40, ie->y - 8);
	harness_button(h, BTN_LEFT, true);
	for (int i = 1; i <= 4; i++)
		harness_move_pointer(h, ie->x + 40 + 10 * i, ie->y - 8 + 5 * i);
	harness_button(h, BTN_LEFT, false);
	harness_roundtrip(h);
	harness_wait_repaint(h);
	CHECK(h->keyboard_focus == e->surface, "the drag took focus from e");
	harness_move_pointer(h, 1015, 760);
	token = get_token(h, true, e->surface);
	h->before_map = activate_before_map;
	h->before_map_data = token;
	c = harness_window_create(h, 200, 150, "c");
	CHECK(h->keyboard_focus == c->surface,
	      "a new window of the focused client did not take focus after a "
	      "titlebar drag");
	free(token);
	harness_window_destroy(c);
	harness_window_destroy(e);
	snprintf(action, sizeof action, "%s/token", directory);
	unlink(action);
	unlink(script);
	rmdir(directory);

	xdg_activation_v1_destroy(activation);
	wl_registry_destroy(registry);
	harness_window_destroy(a);
	harness_window_destroy(b);
	status = harness_stop(h);
	CHECK(status == 0, "polo exited with %d on SIGTERM", status);
	printf("ok\n");
	return 0;
}
