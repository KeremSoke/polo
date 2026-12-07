/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A fullscreen window, then a terminal and another window opened over it:
 * each new window takes the focus, and closing the last one gives it back
 * to the terminal, not to the fullscreen window. A window opened while the
 * fullscreen window has focus takes it too.
 */

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <linux/input.h>

#include "harness.h"

static void
settle(struct harness *h)
{
	for (int i = 0; i < 10; i++) {
		harness_roundtrip(h);
		usleep(10000);
	}
}

static const char *
name_of(struct harness *h, struct harness_window **all, const char **names,
	int n)
{
	for (int i = 0; i < n; i++)
		if (all[i] && h->keyboard_focus == all[i]->surface)
			return names[i];
	return h->keyboard_focus ? "something else" : "nothing";
}

int
main(int argc, char **argv)
{
	struct harness *h = harness_start(argc, argv);
	const char *names[] = { "fullscreen", "terminal", "app" };
	struct harness_window *w[3] = { NULL, NULL, NULL };

	w[0] = harness_window_create(h, 400, 300, "fullscreen");
	xdg_toplevel_set_fullscreen(w[0]->xdg_toplevel, NULL);
	settle(h);
	CHECK(h->keyboard_focus == w[0]->surface, "fullscreen: %s has focus",
	      name_of(h, w, names, 3));

	w[1] = harness_window_create(h, 400, 300, "terminal");
	settle(h);
	CHECK(h->keyboard_focus == w[1]->surface,
	      "the terminal did not take focus, %s has it",
	      name_of(h, w, names, 3));

	harness_key(h, KEY_A, true);
	harness_key(h, KEY_A, false);
	settle(h);
	w[2] = harness_window_create(h, 400, 300, "app");
	settle(h);
	CHECK(h->keyboard_focus == w[2]->surface,
	      "the app did not take focus, %s has it",
	      name_of(h, w, names, 3));

	harness_window_destroy(w[2]);
	w[2] = NULL;
	settle(h);
	CHECK(h->keyboard_focus == w[1]->surface,
	      "closing the app gave focus to %s, not the terminal",
	      name_of(h, w, names, 3));

	harness_click(h, 50, 50);
	settle(h);
	CHECK(h->keyboard_focus == w[0]->surface,
	      "a click on the fullscreen window gave focus to %s",
	      name_of(h, w, names, 3));
	harness_key(h, KEY_A, true);
	harness_key(h, KEY_A, false);
	settle(h);
	w[2] = harness_window_create(h, 400, 300, "app");
	settle(h);
	CHECK(h->keyboard_focus == w[2]->surface,
	      "an app opened over the focused fullscreen window did not "
	      "take focus, %s has it",
	      name_of(h, w, names, 3));
	harness_window_destroy(w[2]);
	settle(h);

	harness_window_destroy(w[1]);
	harness_window_destroy(w[0]);
	CHECK(harness_stop(h) == 0, "polo did not stop cleanly");
	printf("ok\n");
	return 0;
}
