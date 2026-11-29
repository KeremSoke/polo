/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A window closed with a newer buffer committed but not yet painted gets
 * both buffers back: the one on screen too, with no close animation and
 * after one. Chromium reuses the wl_surface and draws again only once it
 * has its buffers back (issue #39).
 */

#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <gbm.h>

#include "harness.h"
#include "linux-dmabuf-v1-client-protocol.h"

/* Mesa keeps what its one-time driver setup allocated after the GBM device
 * goes. Polo is its own process and is still checked. */
int
__lsan_is_turned_off(void);

int
__lsan_is_turned_off(void)
{
	return 1;
}

static struct zwp_linux_dmabuf_v1 *dmabuf;
static struct gbm_device *gbm;
static int gbm_fd = -1;
static struct gbm_bo *bos[8];
static int n_bos;

static void
global(void *data, struct wl_registry *registry, uint32_t name,
       const char *interface, uint32_t version)
{
	if (strcmp(interface, zwp_linux_dmabuf_v1_interface.name) == 0)
		dmabuf = wl_registry_bind(registry, name,
					  &zwp_linux_dmabuf_v1_interface, 3);
}

static void
global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
}

static const struct wl_registry_listener registry_listener = { global,
							       global_remove };

/* A dmabuf when the GL renderer runs (it keeps those, while it copies SHM
 * buffers and lets them go at once), an SHM buffer otherwise. */
static struct wl_buffer *
buffer_new(struct harness *h, uint32_t argb)
{
	struct zwp_linux_buffer_params_v1 *params;
	struct wl_buffer *buffer;
	struct gbm_bo *bo;
	uint32_t stride;
	void *map_data = NULL;
	uint32_t *p;
	int fd;

	if (!gbm)
		return harness_buffer_create_colour(h->shm, 320, 200, argb);
	bo = gbm_bo_create(gbm, 320, 200, GBM_FORMAT_XRGB8888,
			   GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR);
	CHECK(bo, "gbm_bo_create: %s", strerror(errno));
	CHECK(n_bos < 8, "too many buffers");
	bos[n_bos++] = bo;
	p = gbm_bo_map(bo, 0, 0, 320, 200, GBM_BO_TRANSFER_WRITE, &stride,
		       &map_data);
	CHECK(p, "gbm_bo_map");
	for (uint32_t y = 0; y < 200; y++)
		for (uint32_t x = 0; x < 320; x++)
			p[y * stride / 4 + x] = argb;
	gbm_bo_unmap(bo, map_data);
	fd = gbm_bo_get_fd(bo);
	params = zwp_linux_dmabuf_v1_create_params(dmabuf);
	zwp_linux_buffer_params_v1_add(params, fd, 0, gbm_bo_get_offset(bo, 0),
				       gbm_bo_get_stride(bo), 0, 0);
	buffer = zwp_linux_buffer_params_v1_create_immed(
		params, 320, 200, GBM_FORMAT_XRGB8888, 0);
	zwp_linux_buffer_params_v1_destroy(params);
	close(fd);
	return buffer;
}

struct window {
	struct wl_surface *surface;
	struct xdg_surface *xdg;
	struct xdg_toplevel *toplevel;
	uint32_t serial;
	bool configured;
};

static void
released(void *data, struct wl_buffer *buffer)
{
	*(bool *)data = true;
}

static const struct wl_buffer_listener buffer_listener = { released };

static void
xdg_configure(void *data, struct xdg_surface *xdg, uint32_t serial)
{
	struct window *w = data;

	w->serial = serial;
	w->configured = true;
}

static const struct xdg_surface_listener xdg_listener = { xdg_configure };

static void
pump(struct harness *h, int ms)
{
	struct timespec tick = { 0, 10 * 1000000L };

	for (int i = 0; i < ms / 10; i++) {
		nanosleep(&tick, NULL);
		harness_roundtrip(h);
	}
}

static void
show(struct harness *h, struct window *w, struct wl_buffer *buffer)
{
	w->xdg = xdg_wm_base_get_xdg_surface(h->wm_base, w->surface);
	xdg_surface_add_listener(w->xdg, &xdg_listener, w);
	w->toplevel = xdg_surface_get_toplevel(w->xdg);
	xdg_toplevel_set_title(w->toplevel, "unmap release");
	w->configured = false;
	wl_surface_commit(w->surface);
	for (int i = 0; i < 200 && !w->configured; i++)
		pump(h, 10);
	CHECK(w->configured, "no configure");
	xdg_surface_ack_configure(w->xdg, w->serial);
	wl_surface_attach(w->surface, buffer, 0, 0);
	wl_surface_damage_buffer(w->surface, 0, 0, INT32_MAX, INT32_MAX);
	harness_wait_frame(h, w->surface);
	harness_wait_frame(h, w->surface);
}

static void
close_with_pending(struct harness *h, const char *animation)
{
	struct window w = { 0 };
	bool a_released = false, b_released = false, c_released = false;
	struct wl_buffer *a = buffer_new(h, 0xff2060c0);
	struct wl_buffer *b = buffer_new(h, 0xffc06020);
	struct wl_buffer *c = buffer_new(h, 0xff20c060);

	harness_set_setting(h, "org.mate.polo.effects", "close-animation",
			    animation);
	wl_buffer_add_listener(a, &buffer_listener, &a_released);
	wl_buffer_add_listener(b, &buffer_listener, &b_released);
	wl_buffer_add_listener(c, &buffer_listener, &c_released);
	w.surface = wl_compositor_create_surface(h->compositor);
	show(h, &w, a);
	CHECK(!a_released, "%s: the buffer on screen was released", animation);

	/* As Chromium closes a window while it draws: a newer buffer, then
	 * the role and a null buffer, in one flush with no repaint between. */
	wl_surface_attach(w.surface, b, 0, 0);
	wl_surface_damage_buffer(w.surface, 0, 0, INT32_MAX, INT32_MAX);
	wl_surface_commit(w.surface);
	xdg_toplevel_destroy(w.toplevel);
	xdg_surface_destroy(w.xdg);
	wl_surface_attach(w.surface, NULL, 0, 0);
	wl_surface_commit(w.surface);
	for (int i = 0; i < 300 && !(a_released && b_released); i++)
		pump(h, 10);
	CHECK(b_released, "%s: the buffer never painted was not released",
	      animation);
	CHECK(a_released, "%s: the buffer on screen when the window closed "
	      "was not released", animation);

	show(h, &w, c);
	xdg_toplevel_destroy(w.toplevel);
	xdg_surface_destroy(w.xdg);
	wl_surface_attach(w.surface, NULL, 0, 0);
	wl_surface_commit(w.surface);
	for (int i = 0; i < 300 && !c_released; i++)
		pump(h, 10);
	CHECK(c_released, "%s: the buffer of the window shown again was not "
	      "released", animation);
	wl_surface_destroy(w.surface);
	wl_buffer_destroy(a);
	wl_buffer_destroy(b);
	wl_buffer_destroy(c);
	while (n_bos > 0)
		gbm_bo_destroy(bos[--n_bos]);
}

int
main(int argc, char **argv)
{
	struct harness *h;
	struct wl_registry *registry = NULL;
	bool gl = argc > 2 && strcmp(argv[2], "gl") == 0;

	if (gl) {
		glob_t g;
		int fd = -1;

		if (glob("/dev/dri/renderD*", 0, NULL, &g) == 0) {
			fd = open(g.gl_pathv[0], O_RDWR | O_CLOEXEC);
			globfree(&g);
		}
		if (fd < 0 || !(gbm = gbm_create_device(fd)))
			return 77;
		gbm_fd = fd;
		setenv("POLO_TEST_RENDERER", "--renderer=gl", 1);
	}
	h = harness_start(argc, argv);
	if (gl) {
		registry = wl_display_get_registry(h->display);
		wl_registry_add_listener(registry, &registry_listener, NULL);
		harness_roundtrip(h);
		if (!dmabuf) {
			wl_registry_destroy(registry);
			CHECK(harness_stop(h) == 0, "polo did not stop cleanly");
			return 77;
		}
	}
	close_with_pending(h, "'none'");
	close_with_pending(h, "'fade'");
	if (dmabuf)
		zwp_linux_dmabuf_v1_destroy(dmabuf);
	if (registry)
		wl_registry_destroy(registry);
	CHECK(harness_stop(h) == 0, "polo did not stop cleanly");
	if (gbm) {
		gbm_device_destroy(gbm);
		close(gbm_fd);
	}
	return 0;
}
