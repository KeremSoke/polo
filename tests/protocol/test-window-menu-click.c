/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * argv[2]: polo-shell-ui. Input comes with monotonic times, as from libinput.
 * A quick right click on a title bar, with the pointer kept still, leaves the
 * window menu open. Holding the button past GTK's click time and letting go
 * closes it.
 */
#include <linux/input-event-codes.h>
#include <stdlib.h>
#include <time.h>

#include "harness.h"

static void
wait_ms(struct harness *h, int ms)
{
	struct timespec step = { 0, 10 * 1000000L };

	for (int i = 0; i < ms / 10; i++) {
		harness_roundtrip(h);
		nanosleep(&step, NULL);
	}
}

static int
changed(struct harness *h, const uint32_t *before, int width, int height)
{
	int w, hh, n = 0;
	uint32_t *now = harness_capture(h, &w, &hh);

	CHECK(now && w == width && hh == height, "cannot capture");
	for (int i = 0; i < width * height; i++)
		n += (now[i] & 0xffffff) != (before[i] & 0xffffff);
	free(now);
	return n;
}

static int
right_click(struct harness *h, int hold_ms)
{
	int width, height;
	uint32_t *before = harness_capture(h, &width, &height);

	CHECK(before, "cannot capture");
	harness_button(h, BTN_RIGHT, true);
	if (hold_ms)
		wait_ms(h, hold_ms);
	harness_button(h, BTN_RIGHT, false);
	wait_ms(h, 800);
	int n = changed(h, before, width, height);

	harness_key(h, KEY_ESC, true);
	harness_key(h, KEY_ESC, false);
	wait_ms(h, 500);
	CHECK(changed(h, before, width, height) == 0,
	      "the window menu did not go away");
	free(before);
	return n;
}

int
main(int argc, char **argv)
{
	CHECK(argc >= 3, "usage: %s POLO POLO-SHELL-UI", argv[0]);
	setenv("POLO_SHELL_UI", argv[2], 1);
	setenv("POLO_TEST_INPUT_CLOCK", "monotonic", 1);
	struct harness *h = harness_start(argc, argv);

	for (int i = 0; i < 300 && h->shell_ui_binds == 0; i++)
		wait_ms(h, 10);
	CHECK(h->shell_ui_binds == 1, "polo-shell-ui did not bind");
	struct harness_window *w =
		harness_window_create_decorated(h, 500, 400, "menu");

	wait_ms(h, 300);
	const struct harness_window_info *info = harness_window_info(w);

	CHECK(info->y > 10, "the window has no title bar");
	harness_move_pointer(h, info->x + 120, info->y - 10);
	wait_ms(h, 200);

	CHECK(right_click(h, 0) > 10000,
	      "an instant right click closed the window menu");
	CHECK(right_click(h, 150) > 10000,
	      "a quick right click closed the window menu");
	CHECK(right_click(h, 700) == 0,
	      "the window menu stayed open after a long press");

	harness_window_destroy(w);
	CHECK(harness_stop(h) == 0, "polo did not stop cleanly");
	return 0;
}
