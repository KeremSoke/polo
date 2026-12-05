/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * argv[2]: polo-shell-ui. The window menu opened by a right press on a title
 * bar comes up under the pointer; held past GTK's click time and released,
 * it closes, and the pointer is on the title bar again: its cursor is drawn,
 * where it is and after moving along the title bar.
 */
#include <linux/input-event-codes.h>
#include <stdlib.h>
#include <time.h>

#include "harness.h"

#define AROUND 24

static void
wait_ms(struct harness *h, int ms)
{
	struct timespec step = { 0, 10 * 1000000L };

	for (int i = 0; i < ms / 10; i++) {
		harness_roundtrip(h);
		nanosleep(&step, NULL);
	}
}

/* The pixels around (x, y), where the cursor is drawn. */
static uint32_t *
around(struct harness *h, int x, int y)
{
	int width, height;
	uint32_t *screen = harness_capture(h, &width, &height);
	uint32_t *patch = calloc(AROUND * AROUND, sizeof *patch);

	CHECK(screen && patch, "cannot capture");
	for (int j = 0; j < AROUND; j++)
		for (int i = 0; i < AROUND; i++)
			patch[j * AROUND + i] =
				screen[(y + j) * width + x + i] & 0xffffff;
	free(screen);
	return patch;
}

static int
differing(const uint32_t *a, const uint32_t *b)
{
	int n = 0;

	for (int i = 0; i < AROUND * AROUND; i++)
		n += a[i] != b[i];
	return n;
}

static int
changed_on_screen(struct harness *h, const uint32_t *before, int width,
		  int height)
{
	int w, hh, n = 0;
	uint32_t *now = harness_capture(h, &w, &hh);

	CHECK(now && w == width && hh == height, "cannot capture");
	for (int i = 0; i < width * height; i++)
		n += (now[i] & 0xffffff) != (before[i] & 0xffffff);
	free(now);
	return n;
}

int
main(int argc, char **argv)
{
	CHECK(argc >= 3, "usage: %s POLO POLO-SHELL-UI", argv[0]);
	setenv("POLO_SHELL_UI", argv[2], 1);
	struct harness *h = harness_start(argc, argv);
	int width, height;

	for (int i = 0; i < 300 && h->shell_ui_binds == 0; i++)
		wait_ms(h, 10);
	CHECK(h->shell_ui_binds == 1, "polo-shell-ui did not bind");
	struct harness_window *w =
		harness_window_create_decorated(h, 500, 400, "menu");

	wait_ms(h, 300);
	const struct harness_window_info *info = harness_window_info(w);
	int x = info->x + 120, y = info->y - 10;

	CHECK(info->y > 10, "the window has no title bar");
	harness_move_pointer(h, x, y);
	wait_ms(h, 200);
	uint32_t *before = harness_capture(h, &width, &height);
	uint32_t *cursor = around(h, x, y);

	harness_button(h, BTN_RIGHT, true);
	wait_ms(h, 700);
	CHECK(changed_on_screen(h, before, width, height) > 10000,
	      "no window menu while the button is held");
	harness_button(h, BTN_RIGHT, false);
	wait_ms(h, 700);
	uint32_t *after = around(h, x, y);

	CHECK(differing(cursor, after) == 0,
	      "after the menu closed the cursor is not drawn (%d pixels "
	      "differ)",
	      differing(cursor, after));

	harness_move_pointer(h, x + 30, y);
	wait_ms(h, 300);
	uint32_t *moved = around(h, x + 30, y);

	CHECK(differing(cursor, moved) == 0,
	      "moving along the title bar does not bring the cursor back "
	      "(%d pixels differ)",
	      differing(cursor, moved));

	free(before);
	free(cursor);
	free(after);
	free(moved);
	harness_window_destroy(w);
	CHECK(harness_stop(h) == 0, "polo did not stop cleanly");
	return 0;
}
