/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ext_image_copy_capture_manager_v1 into a dmabuf on the GL renderer: an
 * output session offers the render node and a linear format, a capture into
 * a GBM buffer matches an shm capture of the same screen pixel for pixel,
 * follows a redraw, and a buffer of the wrong size fails with
 * buffer_constraints (issue #57).
 */

#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <poll.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <drm_fourcc.h>
#include <gbm.h>
#include <xf86drm.h>

#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"
#include "harness.h"
#include "linux-dmabuf-v1-client-protocol.h"

#define FIRST_COLOUR 0xff3070c0u
#define SECOND_COLOUR 0xff20a040u

/* Mesa keeps what its one-time driver setup allocated after the GBM device
 * goes. Polo is its own process and is still checked. */
int
__lsan_is_turned_off(void);

int
__lsan_is_turned_off(void)
{
	return 1;
}

struct client {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_shm *shm;
	struct wl_output *output;
	struct zwp_linux_dmabuf_v1 *dmabuf;
	struct ext_image_copy_capture_manager_v1 *manager;
	struct ext_output_image_capture_source_manager_v1 *output_sources;
};

struct session {
	struct ext_image_copy_capture_session_v1 *proxy;
	int width, height;
	uint32_t shm_format;
	bool has_device;
	dev_t device;
	uint32_t dmabuf_format;
	bool linear;
	bool done, stopped;
};

struct frame {
	struct ext_image_copy_capture_frame_v1 *proxy;
	bool ready, failed;
	uint32_t reason;
};

struct gpu_buffer {
	struct gbm_bo *bo;
	struct wl_buffer *buffer;
	int width, height;
};

static void
global(void *data, struct wl_registry *registry, uint32_t name,
       const char *interface, uint32_t version)
{
	struct client *c = data;

	if (strcmp(interface,
		   ext_image_copy_capture_manager_v1_interface.name) == 0)
		c->manager = wl_registry_bind(
			registry, name,
			&ext_image_copy_capture_manager_v1_interface, 1);
	else if (strcmp(interface,
			ext_output_image_capture_source_manager_v1_interface
				.name) == 0)
		c->output_sources = wl_registry_bind(
			registry, name,
			&ext_output_image_capture_source_manager_v1_interface,
			1);
	else if (strcmp(interface, zwp_linux_dmabuf_v1_interface.name) == 0)
		c->dmabuf = wl_registry_bind(registry, name,
					     &zwp_linux_dmabuf_v1_interface, 3);
	else if (strcmp(interface, wl_shm_interface.name) == 0)
		c->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	else if (strcmp(interface, wl_output_interface.name) == 0 && !c->output)
		c->output = wl_registry_bind(registry, name,
					     &wl_output_interface, 1);
}

static void
global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
}

static const struct wl_registry_listener registry_listener = { global,
							       global_remove };

static void
session_buffer_size(void *data, struct ext_image_copy_capture_session_v1 *proxy,
		    uint32_t width, uint32_t height)
{
	struct session *s = data;

	s->width = (int)width;
	s->height = (int)height;
}

static void
session_shm_format(void *data, struct ext_image_copy_capture_session_v1 *proxy,
		   uint32_t format)
{
	((struct session *)data)->shm_format = format;
}

static void
session_dmabuf_device(void *data,
		      struct ext_image_copy_capture_session_v1 *proxy,
		      struct wl_array *device)
{
	struct session *s = data;

	CHECK(device->size == sizeof s->device, "dmabuf_device of %zu bytes",
	      device->size);
	memcpy(&s->device, device->data, sizeof s->device);
	s->has_device = true;
}

static void
session_dmabuf_format(void *data,
		      struct ext_image_copy_capture_session_v1 *proxy,
		      uint32_t format, struct wl_array *modifiers)
{
	struct session *s = data;
	uint64_t *modifier;

	CHECK(s->has_device, "dmabuf_format came before dmabuf_device");
	s->dmabuf_format = format;
	wl_array_for_each(modifier, modifiers) s->linear |=
		*modifier == DRM_FORMAT_MOD_LINEAR;
}

static void
session_done(void *data, struct ext_image_copy_capture_session_v1 *proxy)
{
	((struct session *)data)->done = true;
}

static void
session_stopped(void *data, struct ext_image_copy_capture_session_v1 *proxy)
{
	((struct session *)data)->stopped = true;
}

static const struct ext_image_copy_capture_session_v1_listener
	session_listener = {
		.buffer_size = session_buffer_size,
		.shm_format = session_shm_format,
		.dmabuf_device = session_dmabuf_device,
		.dmabuf_format = session_dmabuf_format,
		.done = session_done,
		.stopped = session_stopped,
	};

static void
frame_transform(void *data, struct ext_image_copy_capture_frame_v1 *proxy,
		uint32_t transform)
{
}

static void
frame_damage(void *data, struct ext_image_copy_capture_frame_v1 *proxy,
	     int32_t x, int32_t y, int32_t width, int32_t height)
{
}

static void
frame_presentation_time(void *data,
			struct ext_image_copy_capture_frame_v1 *proxy,
			uint32_t sec_hi, uint32_t sec_lo, uint32_t nsec)
{
}

static void
frame_ready(void *data, struct ext_image_copy_capture_frame_v1 *proxy)
{
	((struct frame *)data)->ready = true;
}

static void
frame_failed(void *data, struct ext_image_copy_capture_frame_v1 *proxy,
	     uint32_t reason)
{
	struct frame *f = data;

	f->failed = true;
	f->reason = reason;
}

static const struct ext_image_copy_capture_frame_v1_listener frame_listener = {
	.transform = frame_transform,
	.damage = frame_damage,
	.presentation_time = frame_presentation_time,
	.ready = frame_ready,
	.failed = frame_failed,
};

static bool
wait_for(struct wl_display *display, bool *a, bool *b, int ms)
{
	struct timespec start, now;
	struct pollfd pfd = { .fd = wl_display_get_fd(display),
			      .events = POLLIN };

	clock_gettime(CLOCK_MONOTONIC, &start);
	while (!*a && !*b) {
		long elapsed;

		wl_display_dispatch_pending(display);
		wl_display_flush(display);
		if (*a || *b)
			break;
		clock_gettime(CLOCK_MONOTONIC, &now);
		elapsed = (now.tv_sec - start.tv_sec) * 1000 +
			(now.tv_nsec - start.tv_nsec) / 1000000;
		if (elapsed >= ms)
			break;
		if (poll(&pfd, 1, (int)(ms - elapsed)) > 0)
			CHECK(wl_display_dispatch(display) >= 0,
			      "the capture client lost the connection");
	}
	return *a || *b;
}

static void
session_open(struct client *c, struct session *s,
	     struct ext_image_capture_source_v1 *source)
{
	memset(s, 0, sizeof *s);
	s->proxy = ext_image_copy_capture_manager_v1_create_session(c->manager,
								    source, 0);
	ext_image_copy_capture_session_v1_add_listener(s->proxy,
						       &session_listener, s);
	wl_display_roundtrip(c->display);
}

static void
capture(struct client *c, struct session *s, struct wl_buffer *buffer,
	int width, int height, struct frame *f)
{
	memset(f, 0, sizeof *f);
	f->proxy = ext_image_copy_capture_session_v1_create_frame(s->proxy);
	ext_image_copy_capture_frame_v1_add_listener(f->proxy, &frame_listener,
						     f);
	ext_image_copy_capture_frame_v1_attach_buffer(f->proxy, buffer);
	ext_image_copy_capture_frame_v1_damage_buffer(f->proxy, 0, 0, width,
						      height);
	ext_image_copy_capture_frame_v1_capture(f->proxy);
	CHECK(wait_for(c->display, &f->ready, &f->failed, 3000),
	      "no frame came");
}

static bool
glob_render_node_missing(void)
{
	glob_t g;
	bool missing = glob("/dev/dri/renderD*", 0, NULL, &g) != 0;

	if (!missing)
		globfree(&g);
	return missing;
}

static struct gbm_device *
open_gbm(dev_t device, int *fd)
{
	drmDevicePtr dev;
	struct gbm_device *gbm = NULL;

	*fd = -1;
	if (drmGetDeviceFromDevId(device, 0, &dev) != 0)
		return NULL;
	if (dev->available_nodes & (1 << DRM_NODE_RENDER))
		*fd = open(dev->nodes[DRM_NODE_RENDER], O_RDWR | O_CLOEXEC);
	drmFreeDevice(&dev);
	if (*fd >= 0 && !(gbm = gbm_create_device(*fd))) {
		close(*fd);
		*fd = -1;
	}
	return gbm;
}

static struct gpu_buffer
gpu_buffer_new(struct client *c, struct gbm_device *gbm, int width, int height,
	       uint32_t format)
{
	struct gpu_buffer b = { .width = width, .height = height };
	uint64_t modifier = DRM_FORMAT_MOD_LINEAR;
	struct zwp_linux_buffer_params_v1 *params;
	int fd;

	b.bo = gbm_bo_create_with_modifiers2(
		gbm, width, height, format, &modifier, 1, GBM_BO_USE_RENDERING);
	CHECK(b.bo, "gbm_bo_create_with_modifiers2: %s", strerror(errno));
	fd = gbm_bo_get_fd(b.bo);
	params = zwp_linux_dmabuf_v1_create_params(c->dmabuf);
	zwp_linux_buffer_params_v1_add(params, fd, 0,
				       gbm_bo_get_offset(b.bo, 0),
				       gbm_bo_get_stride(b.bo), 0, 0);
	b.buffer = zwp_linux_buffer_params_v1_create_immed(params, width,
							   height, format, 0);
	zwp_linux_buffer_params_v1_destroy(params);
	close(fd);
	return b;
}

static void
gpu_buffer_free(struct gpu_buffer *b)
{
	wl_buffer_destroy(b->buffer);
	gbm_bo_destroy(b->bo);
}

static uint32_t *
gpu_buffer_read(struct gpu_buffer *b)
{
	uint32_t stride;
	void *map_data = NULL;
	uint8_t *p = gbm_bo_map(b->bo, 0, 0, b->width, b->height,
				GBM_BO_TRANSFER_READ, &stride, &map_data);
	uint32_t *pixels = malloc((size_t)b->width * b->height * 4);

	CHECK(p && pixels, "gbm_bo_map");
	for (int y = 0; y < b->height; y++)
		memcpy(pixels + (size_t)y * b->width, p + (size_t)y * stride,
		       (size_t)b->width * 4);
	gbm_bo_unmap(b->bo, map_data);
	return pixels;
}

static struct wl_buffer *
shm_buffer_new(struct wl_shm *shm, int width, int height, uint32_t format,
	       uint32_t **pixels, size_t *size)
{
	int fd = memfd_create("capture", MFD_CLOEXEC);
	struct wl_shm_pool *pool;
	struct wl_buffer *buffer;

	*size = (size_t)width * height * 4;
	CHECK(fd >= 0 && ftruncate(fd, (off_t)*size) == 0, "no shm");
	*pixels = mmap(NULL, *size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	CHECK(*pixels != MAP_FAILED, "mmap");
	pool = wl_shm_create_pool(shm, fd, (int32_t)*size);
	buffer = wl_shm_pool_create_buffer(pool, 0, width, height, width * 4,
					   format);
	wl_shm_pool_destroy(pool);
	close(fd);
	return buffer;
}

static void
redraw(struct harness *h, struct harness_window *w, uint32_t colour)
{
	uint32_t *pixels;
	size_t size;
	struct wl_buffer *buffer =
		shm_buffer_new(h->shm, w->width, w->height,
			       WL_SHM_FORMAT_ARGB8888, &pixels, &size);

	for (int i = 0; i < w->width * w->height; i++)
		pixels[i] = colour;
	munmap(pixels, size);
	wl_surface_attach(w->surface, buffer, 0, 0);
	wl_surface_damage_buffer(w->surface, 0, 0, w->width, w->height);
	if (w->buffer)
		wl_buffer_destroy(w->buffer);
	w->buffer = buffer;
	harness_wait_frame(h, w->surface);
}

static int
differing(const uint32_t *a, const uint32_t *b, size_t n)
{
	int wrong = 0;

	for (size_t i = 0; i < n; i++)
		wrong += (a[i] & 0xffffff) != (b[i] & 0xffffff);
	return wrong;
}

int
main(int argc, char **argv)
{
	struct harness *h;
	struct harness_window *w;
	const struct harness_window_info *info;
	struct client c = { 0 };
	struct session out, shm_out;
	struct frame f;
	struct gpu_buffer gpu, small;
	struct gbm_device *gbm;
	struct wl_buffer *shm_buffer;
	uint32_t *shm_pixels, *gpu_pixels;
	size_t shm_size;
	int gbm_fd;

	if (glob_render_node_missing())
		return 77;
	setenv("POLO_TEST_RENDERER", "--renderer=gl", 1);
	h = harness_start(argc, argv);
	w = harness_window_create(h, 200, 150, "capture");
	info = harness_window_info(w);
	CHECK(info->known, "no window geometry");
	redraw(h, w, FIRST_COLOUR);

	c.display = wl_display_connect(h->socket);
	CHECK(c.display, "cannot connect");
	c.registry = wl_display_get_registry(c.display);
	wl_registry_add_listener(c.registry, &registry_listener, &c);
	wl_display_roundtrip(c.display);
	CHECK(c.manager && c.output_sources && c.shm && c.output,
	      "missing globals");
	if (!c.dmabuf) {
		wl_display_disconnect(c.display);
		CHECK(harness_stop(h) == 0, "polo did not stop cleanly");
		return 77;
	}

	struct ext_image_capture_source_v1 *source =
		ext_output_image_capture_source_manager_v1_create_source(
			c.output_sources, c.output);

	session_open(&c, &out, source);
	CHECK(out.done && !out.stopped && out.width == HARNESS_OUTPUT_WIDTH &&
		      out.height == HARNESS_OUTPUT_HEIGHT,
	      "output constraints %dx%d", out.width, out.height);
	if (!out.has_device) {
		ext_image_copy_capture_session_v1_destroy(out.proxy);
		wl_display_disconnect(c.display);
		CHECK(harness_stop(h) == 0, "polo did not stop cleanly");
		return 77;
	}
	CHECK(out.dmabuf_format && out.linear,
	      "the GL renderer offers no linear dmabuf format (0x%x)",
	      out.dmabuf_format);
	gbm = open_gbm(out.device, &gbm_fd);
	CHECK(gbm, "cannot open a GBM device for the offered dmabuf device");

	gpu = gpu_buffer_new(&c, gbm, out.width, out.height, out.dmabuf_format);
	capture(&c, &out, gpu.buffer, out.width, out.height, &f);
	CHECK(f.ready && !f.failed, "the dmabuf frame failed with %u",
	      f.reason);
	ext_image_copy_capture_frame_v1_destroy(f.proxy);

	session_open(&c, &shm_out, source);
	shm_buffer = shm_buffer_new(c.shm, shm_out.width, shm_out.height,
				    shm_out.shm_format, &shm_pixels, &shm_size);
	capture(&c, &shm_out, shm_buffer, shm_out.width, shm_out.height, &f);
	CHECK(f.ready && !f.failed, "the shm frame failed with %u", f.reason);
	ext_image_copy_capture_frame_v1_destroy(f.proxy);

	gpu_pixels = gpu_buffer_read(&gpu);
	int cx = info->x + info->width / 2, cy = info->y + info->height / 2;

	CHECK((gpu_pixels[cy * out.width + cx] & 0xffffff) ==
		      (FIRST_COLOUR & 0xffffff),
	      "the window is not in the dmabuf capture: 0x%08x",
	      gpu_pixels[cy * out.width + cx]);
	int wrong = differing(gpu_pixels, shm_pixels,
			      (size_t)out.width * out.height);

	CHECK(wrong == 0, "%d dmabuf pixels differ from the shm capture",
	      wrong);
	free(gpu_pixels);

	redraw(h, w, SECOND_COLOUR);
	capture(&c, &out, gpu.buffer, out.width, out.height, &f);
	CHECK(f.ready && !f.failed, "the second dmabuf frame failed");
	ext_image_copy_capture_frame_v1_destroy(f.proxy);
	gpu_pixels = gpu_buffer_read(&gpu);
	CHECK((gpu_pixels[cy * out.width + cx] & 0xffffff) ==
		      (SECOND_COLOUR & 0xffffff),
	      "the redraw is not in the dmabuf capture: 0x%08x",
	      gpu_pixels[cy * out.width + cx]);
	free(gpu_pixels);

	small = gpu_buffer_new(&c, gbm, out.width / 2, out.height / 2,
			       out.dmabuf_format);
	out.done = false;
	capture(&c, &out, small.buffer, small.width, small.height, &f);
	CHECK(f.failed &&
		      f.reason ==
			      EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS,
	      "a dmabuf of the wrong size got ready %d reason %u", f.ready,
	      f.reason);
	ext_image_copy_capture_frame_v1_destroy(f.proxy);

	gpu_buffer_free(&small);
	gpu_buffer_free(&gpu);
	munmap(shm_pixels, shm_size);
	wl_buffer_destroy(shm_buffer);
	ext_image_copy_capture_session_v1_destroy(shm_out.proxy);
	ext_image_copy_capture_session_v1_destroy(out.proxy);
	ext_image_capture_source_v1_destroy(source);
	ext_output_image_capture_source_manager_v1_destroy(c.output_sources);
	ext_image_copy_capture_manager_v1_destroy(c.manager);
	zwp_linux_dmabuf_v1_destroy(c.dmabuf);
	wl_shm_destroy(c.shm);
	wl_output_destroy(c.output);
	wl_registry_destroy(c.registry);
	wl_display_disconnect(c.display);
	harness_window_destroy(w);
	CHECK(harness_stop(h) == 0, "polo did not stop cleanly");
	gbm_device_destroy(gbm);
	close(gbm_fd);
	return 0;
}
