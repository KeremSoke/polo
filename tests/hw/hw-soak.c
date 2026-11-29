/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A soak on real KMS: Polo on the DRM backend of a real GPU while a seeded
 * random workload plugs and unplugs fake monitors with odd EDIDs on real
 * connectors (through tests/hw/hw-agent.sh) and keeps clients on the
 * overlay, cursor and scanout planes: GBM dmabuf windows, dmabuf
 * subsurfaces above and below their parents, small SHM windows beside them,
 * the pointer hidden and shown over them, fullscreen, the magnifier, expo,
 * idle blanking and VT switches.
 *
 *   hw-soak POLO
 *
 * HW_SECONDS (default 300) and HW_SEED (default the time) set the run,
 * HW_DIR is the run directory (actions.log, EDID files and the agent's
 * fifos), HW_CONNECTORS the connectors to fake monitors on (default
 * HDMI-A-1; empty for none), HW_INTERNAL the internal panel whose EDID a
 * twin copies (default eDP-1). Without the agent's fifos there are no
 * monitor actions. HW_ACTIONS keeps only some actions (comma-separated
 * names). Every action goes to actions.log with its time, flushed, so a
 * crash leaves the last one there.
 */

#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <drm_fourcc.h>
#include <gbm.h>

#include "edid.h"
#include "harness.h"
#include "linux-dmabuf-v1-client-protocol.h"

#define MAX_WINDOWS 20
#define MAX_CONNECTORS 4

enum win_kind {
	WIN_DMABUF,
	WIN_DMABUF_ALPHA,
	WIN_SUBSURFACE,
	WIN_SMALL_SHM,
	WIN_KINDS
};

static const char *const win_kind_names[] = { "dmabuf", "dmabuf-alpha",
					      "subsurface", "small-shm" };

struct buf {
	struct wl_buffer *wl;
	struct gbm_bo *bo;
	void *map;
	size_t size;
	int width, height;
};

struct win {
	bool used;
	int id;
	enum win_kind kind;
	struct wl_surface *surface;
	struct xdg_surface *xdg;
	struct xdg_toplevel *toplevel;
	struct wl_surface *child;
	struct wl_subsurface *sub;
	struct buf bufs[2], child_bufs[2];
	int cur;
	int width, height, child_width, child_height;
	int pending_width, pending_height;
	uint32_t serial;
	bool need_ack, fullscreen, maximized, closed, csd;
	struct zxdg_toplevel_decoration_v1 *decoration;
	struct harness_window info;
};

struct connector {
	char name[32];
	bool on;
	const char *edid;
};

static struct {
	struct harness *h;
	struct wl_subcompositor *subcompositor;
	struct zwp_linux_dmabuf_v1 *dmabuf;
	struct gbm_device *gbm;
	uint64_t mods[2][64];
	int n_mods[2];
	struct wl_surface *cursor;
	struct buf cursor_buf;
	struct win wins[MAX_WINDOWS];
	int next_id;
	struct connector connectors[MAX_CONNECTORS];
	int n_connectors;
	char internal[32];
	const char *dir;
	FILE *log;
	int cmd_fd, reply_fd;
	struct timespec t0;
	unsigned seed;
	bool magnifier, expo;
	char only[512];
	unsigned long steps;
} s;

static double
elapsed(void)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);
	return (double)(now.tv_sec - s.t0.tv_sec) +
	       (double)(now.tv_nsec - s.t0.tv_nsec) / 1e9;
}

static void
note(const char *fmt, ...)
{
	va_list ap;

	fprintf(s.log, "%9.3f ", elapsed());
	va_start(ap, fmt);
	vfprintf(s.log, fmt, ap);
	va_end(ap);
	fputc('\n', s.log);
	fflush(s.log);
	fsync(fileno(s.log));
}

static int
rnd(int n)
{
	return n > 0 ? rand() % n : 0;
}

static void
check_polo(void)
{
	int status;

	if (waitpid(s.h->pid, &status, WNOHANG) != s.h->pid)
		return;
	if (WIFSIGNALED(status))
		note("POLO DIED signal %d", WTERMSIG(status));
	else
		note("POLO EXITED status %d", WEXITSTATUS(status));
	fprintf(stderr, "hw-soak: polo died at step %lu, seed %u\n", s.steps,
		s.seed);
	s.h->pid = 0;
	exit(2);
}

static void
pump(int ms)
{
	struct timespec tick = { 0, 5 * 1000000L };

	for (int i = 0; i < ms / 5; i++) {
		check_polo();
		harness_roundtrip(s.h);
		nanosleep(&tick, NULL);
	}
	check_polo();
	harness_roundtrip(s.h);
}

/* ---- The agent ------------------------------------------------------------ */

static bool
agent(const char *fmt, ...)
{
	char line[600], reply[256];
	va_list ap;
	size_t n = 0;

	if (s.cmd_fd < 0)
		return false;
	va_start(ap, fmt);
	vsnprintf(line, sizeof line - 1, fmt, ap);
	va_end(ap);
	strcat(line, "\n");
	CHECK(write(s.cmd_fd, line, strlen(line)) == (ssize_t)strlen(line),
	      "agent write: %s", strerror(errno));
	while (n < sizeof reply - 1) {
		struct pollfd pfd = { s.reply_fd, POLLIN, 0 };
		char c;

		CHECK(poll(&pfd, 1, 10000) == 1, "agent did not answer: %s",
		      line);
		CHECK(read(s.reply_fd, &c, 1) == 1, "agent read");
		if (c == '\n')
			break;
		reply[n++] = c;
	}
	reply[n] = '\0';
	if (strcmp(reply, "ok") != 0) {
		line[strlen(line) - 1] = '\0';
		note("  agent: %s -> %s", line, reply);
		return false;
	}
	return true;
}

static void
agent_open(void)
{
	char path[600];

	s.cmd_fd = s.reply_fd = -1;
	if (!s.dir)
		return;
	snprintf(path, sizeof path, "%s/cmd", s.dir);
	if (access(path, F_OK) != 0)
		return;
	s.cmd_fd = open(path, O_WRONLY | O_CLOEXEC);
	snprintf(path, sizeof path, "%s/reply", s.dir);
	s.reply_fd = open(path, O_RDONLY | O_CLOEXEC);
	CHECK(s.cmd_fd >= 0 && s.reply_fd >= 0, "agent fifos: %s",
	      strerror(errno));
	CHECK(agent("ping"), "agent ping");
}

/* ---- Buffers -------------------------------------------------------------- */

static uint32_t
pattern(int x, int y, uint32_t base, int phase)
{
	return ((x / 32 + y / 32 + phase) & 1) ? base : (base ^ 0x00ffffff);
}

static void
fill(uint8_t *p, uint32_t stride, int width, int height, uint32_t base,
     int phase)
{
	for (int y = 0; y < height; y++) {
		uint32_t *row = (uint32_t *)(p + (size_t)y * stride);

		for (int x = 0; x < width; x++)
			row[x] = pattern(x, y, base, phase);
	}
}

static void
buf_shm(struct buf *b, int width, int height, uint32_t argb, int phase)
{
	int fd = memfd_create("hw-soak", MFD_CLOEXEC);
	struct wl_shm_pool *pool;

	b->width = width;
	b->height = height;
	b->size = (size_t)width * height * 4;
	CHECK(fd >= 0 && ftruncate(fd, (off_t)b->size) == 0, "memfd");
	b->map = mmap(NULL, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	CHECK(b->map != MAP_FAILED, "mmap");
	fill(b->map, (uint32_t)width * 4, width, height, argb, phase);
	pool = wl_shm_create_pool(s.h->shm, fd, (int32_t)b->size);
	b->wl = wl_shm_pool_create_buffer(pool, 0, width, height, width * 4,
					  WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
}

static bool
buf_dmabuf(struct buf *b, int width, int height, bool alpha, uint32_t argb,
	   int phase)
{
	uint32_t format = alpha ? GBM_FORMAT_ARGB8888 : GBM_FORMAT_XRGB8888;
	const uint64_t *mods = s.mods[alpha];
	int n = s.n_mods[alpha];
	const uint64_t linear = DRM_FORMAT_MOD_LINEAR;
	struct zwp_linux_buffer_params_v1 *params;
	uint32_t stride;
	void *data = NULL;
	uint8_t *p;
	uint64_t modifier;

	b->width = width;
	b->height = height;
	if (getenv("HW_LINEAR") || rnd(2)) {
		mods = &linear;
		n = 1;
	}
	b->bo = n ? gbm_bo_create_with_modifiers2(s.gbm, (uint32_t)width,
						  (uint32_t)height, format, mods,
						  (unsigned)n, GBM_BO_USE_SCANOUT)
		  : NULL;
	if (!b->bo) {
		note("  gbm_bo_create %dx%d failed: %s", width, height,
		     strerror(errno));
		return false;
	}
	p = gbm_bo_map(b->bo, 0, 0, (uint32_t)width, (uint32_t)height,
		       GBM_BO_TRANSFER_WRITE, &stride, &data);
	if (p) {
		fill(p, stride, width, height,
		     alpha ? (argb & 0x00ffffff) | 0x80000000 : argb, phase);
		gbm_bo_unmap(b->bo, data);
	}
	modifier = gbm_bo_get_modifier(b->bo);
	params = zwp_linux_dmabuf_v1_create_params(s.dmabuf);
	for (int i = 0; i < gbm_bo_get_plane_count(b->bo); i++) {
		int fd = gbm_bo_get_fd_for_plane(b->bo, i);

		CHECK(fd >= 0, "gbm_bo_get_fd_for_plane");
		zwp_linux_buffer_params_v1_add(params, fd, (uint32_t)i,
					       gbm_bo_get_offset(b->bo, i),
					       gbm_bo_get_stride_for_plane(b->bo, i),
					       (uint32_t)(modifier >> 32),
					       (uint32_t)(modifier & 0xffffffff));
		close(fd);
	}
	b->wl = zwp_linux_buffer_params_v1_create_immed(params, width, height,
							format, 0);
	zwp_linux_buffer_params_v1_destroy(params);
	return true;
}

static void
buf_free(struct buf *b)
{
	if (b->wl)
		wl_buffer_destroy(b->wl);
	if (b->bo)
		gbm_bo_destroy(b->bo);
	if (b->map)
		munmap(b->map, b->size);
	memset(b, 0, sizeof *b);
}

/* ---- Windows -------------------------------------------------------------- */

static uint32_t
colour(int id)
{
	static const uint32_t c[] = { 0xffd03030, 0xff30a030, 0xff3050d0,
				      0xffd0a020, 0xff20a0a0, 0xffa030a0 };

	return c[id % 6];
}

static void
win_alloc(struct win *w, int width, int height)
{
	for (int i = 0; i < 2; i++) {
		buf_free(&w->bufs[i]);
		if (w->kind == WIN_SMALL_SHM || w->kind == WIN_SUBSURFACE)
			buf_shm(&w->bufs[i], width, height, colour(w->id), i);
		else if (!buf_dmabuf(&w->bufs[i], width, height,
				     w->kind == WIN_DMABUF_ALPHA, colour(w->id), i))
			buf_shm(&w->bufs[i], width, height, colour(w->id), i);
	}
	w->width = width;
	w->height = height;
}

static void
win_draw(struct win *w)
{
	w->cur ^= 1;
	wl_surface_attach(w->surface, w->bufs[w->cur].wl, 0, 0);
	wl_surface_damage_buffer(w->surface, 0, 0, INT32_MAX, INT32_MAX);
	if (w->child && w->child_bufs[w->cur].wl) {
		wl_surface_attach(w->child, w->child_bufs[w->cur].wl, 0, 0);
		wl_surface_damage_buffer(w->child, 0, 0, INT32_MAX, INT32_MAX);
		wl_surface_commit(w->child);
	}
	wl_surface_commit(w->surface);
}

static void
xdg_configure(void *data, struct xdg_surface *xdg, uint32_t serial)
{
	struct win *w = data;

	w->serial = serial;
	w->need_ack = true;
}

static const struct xdg_surface_listener xdg_listener = { xdg_configure };

static void
top_configure(void *data, struct xdg_toplevel *t, int32_t width, int32_t height,
	      struct wl_array *states)
{
	struct win *w = data;

	w->pending_width = width;
	w->pending_height = height;
}

static void
top_close(void *data, struct xdg_toplevel *t)
{
	((struct win *)data)->closed = true;
}

static void
top_bounds(void *data, struct xdg_toplevel *t, int32_t width, int32_t height)
{
}

static void
top_caps(void *data, struct xdg_toplevel *t, struct wl_array *caps)
{
}

static const struct xdg_toplevel_listener top_listener = {
	top_configure, top_close, top_bounds, top_caps
};

static void
win_settle(struct win *w)
{
	int width, height;

	if (!w->need_ack)
		return;
	w->need_ack = false;
	xdg_surface_ack_configure(w->xdg, w->serial);
	width = w->pending_width > 0 ? w->pending_width : w->width;
	height = w->pending_height > 0 ? w->pending_height : w->height;
	if (width > 7680)
		width = 7680;
	if (height > 4320)
		height = 4320;
	if (width != w->width || height != w->height)
		win_alloc(w, width, height);
	win_draw(w);
}

static struct win *
win_free_slot(void)
{
	for (int i = 0; i < MAX_WINDOWS; i++)
		if (!s.wins[i].used)
			return &s.wins[i];
	return NULL;
}

static void
win_destroy(struct win *w)
{
	if (w->decoration)
		zxdg_toplevel_decoration_v1_destroy(w->decoration);
	if (w->sub)
		wl_subsurface_destroy(w->sub);
	if (w->child)
		wl_surface_destroy(w->child);
	xdg_toplevel_destroy(w->toplevel);
	xdg_surface_destroy(w->xdg);
	wl_surface_destroy(w->surface);
	for (int i = 0; i < 2; i++) {
		buf_free(&w->bufs[i]);
		buf_free(&w->child_bufs[i]);
	}
	memset(w, 0, sizeof *w);
}

static void
win_create(enum win_kind kind)
{
	struct win *w = win_free_slot();
	char title[64];
	int width, height;

	if (!w)
		return;
	w->used = true;
	w->id = ++s.next_id;
	w->kind = kind;
	if (kind == WIN_SMALL_SHM) {
		width = 8 + rnd(249);
		height = 8 + rnd(249);
	} else {
		width = 64 + rnd(1600);
		height = 64 + rnd(1000);
	}
	w->surface = wl_compositor_create_surface(s.h->compositor);
	w->info.harness = s.h;
	w->info.surface = w->surface;
	wl_surface_set_user_data(w->surface, &w->info);
	w->xdg = xdg_wm_base_get_xdg_surface(s.h->wm_base, w->surface);
	xdg_surface_add_listener(w->xdg, &xdg_listener, w);
	w->toplevel = xdg_surface_get_toplevel(w->xdg);
	xdg_toplevel_add_listener(w->toplevel, &top_listener, w);
	snprintf(title, sizeof title, "hw %d %s", w->id, win_kind_names[kind]);
	xdg_toplevel_set_title(w->toplevel, title);
	xdg_toplevel_set_app_id(w->toplevel, "org.polo.HwSoak");
	w->csd = s.h->decoration_manager && rnd(2);
	if (w->csd) {
		w->decoration = zxdg_decoration_manager_v1_get_toplevel_decoration(
			s.h->decoration_manager, w->toplevel);
		zxdg_toplevel_decoration_v1_set_mode(
			w->decoration, ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE);
	}
	win_alloc(w, width, height);
	if (kind == WIN_SUBSURFACE) {
		w->child_width = 32 + rnd(width + 64);
		w->child_height = 32 + rnd(height + 64);
		w->child = wl_compositor_create_surface(s.h->compositor);
		w->sub = wl_subcompositor_get_subsurface(s.subcompositor,
							 w->child, w->surface);
		wl_subsurface_set_position(w->sub, rnd(width) - 32,
					   rnd(height) - 32);
		if (rnd(3) == 0)
			wl_subsurface_place_below(w->sub, w->surface);
		if (rnd(2))
			wl_subsurface_set_desync(w->sub);
		for (int i = 0; i < 2; i++)
			if (!buf_dmabuf(&w->child_bufs[i], w->child_width,
					w->child_height, rnd(2),
					colour(w->id + 3), i))
				buf_shm(&w->child_bufs[i], w->child_width,
					w->child_height, colour(w->id + 3), i);
	}
	wl_surface_commit(w->surface);
	note("  window %d %s %dx%d%s%s", w->id, win_kind_names[kind], width,
	     height,
	     kind == WIN_SUBSURFACE ? " with a dmabuf subsurface" : "",
	     w->csd ? ", client-side decorations" : "");
}

static struct win *
win_random(void)
{
	int n = 0, pick;

	for (int i = 0; i < MAX_WINDOWS; i++)
		n += s.wins[i].used;
	if (!n)
		return NULL;
	pick = rnd(n);
	for (int i = 0; i < MAX_WINDOWS; i++)
		if (s.wins[i].used && pick-- == 0)
			return &s.wins[i];
	return NULL;
}

static void
settle_windows(void)
{
	harness_roundtrip(s.h);
	for (int i = 0; i < MAX_WINDOWS; i++) {
		struct win *w = &s.wins[i];

		if (!w->used)
			continue;
		if (w->closed) {
			note("  window %d asked to close", w->id);
			win_destroy(w);
			continue;
		}
		win_settle(w);
	}
}

/* ---- Monitors ------------------------------------------------------------- */

static bool
read_file(const char *pattern_, uint8_t *data, size_t *n)
{
	glob_t g;
	FILE *f;

	if (glob(pattern_, 0, NULL, &g) != 0)
		return false;
	f = fopen(g.gl_pathv[0], "rb");
	globfree(&g);
	if (!f)
		return false;
	*n = fread(data, 1, 512, f);
	fclose(f);
	return *n >= 128;
}

static void
set_edid(struct connector *c)
{
	uint8_t edid[512];
	char path[600];
	size_t n;
	int kind = rnd(HW_EDID_KINDS + 3);
	FILE *f;

	if (kind == HW_EDID_KINDS) {
		c->edid = "none";
		agent("edid %s reset", c->name);
		return;
	}
	if (kind == HW_EDID_KINDS + 1) {
		char glob_path[128];

		snprintf(glob_path, sizeof glob_path, "/sys/class/drm/card*-%s/edid",
			 s.internal);
		if (read_file(glob_path, edid, &n)) {
			c->edid = "twin-of-internal";
			goto write;
		}
		kind = HW_EDID_1080P;
	}
	if (kind == HW_EDID_KINDS + 2) {
		c->edid = "1080p-same-serial";
		n = hw_edid_build(HW_EDID_1080P, 4242, edid);
		goto write;
	}
	c->edid = hw_edid_name((enum hw_edid_kind)kind);
	n = hw_edid_build((enum hw_edid_kind)kind, (uint32_t)rand(), edid);
write:
	snprintf(path, sizeof path, "%s/edid-%s.bin", s.dir, c->name);
	f = fopen(path, "wb");
	CHECK(f && fwrite(edid, 1, n, f) == n, "writing %s", path);
	fclose(f);
	agent("edid %s %s", c->name, path);
}

static void
log_outputs(void)
{
	int n = harness_output_count(s.h);
	char line[1024] = "";

	for (int i = 0; i < s.h->n_output_states; i++) {
		const struct harness_output_state *o = &s.h->output_states[i];
		char one[160];

		snprintf(one, sizeof one, " %s%s %dx%d+%d+%d@%u s%d", o->name,
			 o->enabled ? "" : "(off)", o->width, o->height, o->x,
			 o->y, o->refresh, o->scale);
		strncat(line, one, sizeof line - strlen(line) - 1);
	}
	note("  outputs %d:%s", n, line);
}

static void
monitor_action(void)
{
	struct connector *c = &s.connectors[rnd(s.n_connectors)];
	int what = rnd(10);

	if (what < 3 || !c->on) {
		set_edid(c);
		note("plug %s edid %s", c->name, c->edid);
		agent("force %s on", c->name);
		c->on = true;
	} else if (what < 5) {
		note("unplug %s", c->name);
		agent("force %s off", c->name);
		c->on = false;
	} else if (what < 7) {
		set_edid(c);
		note("swap %s edid %s", c->name, c->edid);
		agent("force %s off", c->name);
		agent("force %s on", c->name);
	} else if (what < 9) {
		int n = 2 + rnd(11);

		note("flap %s %d times", c->name, n);
		for (int i = 0; i < n; i++) {
			struct timespec gap = { 0, rnd(50) * 1000000L };

			c->on = !c->on;
			agent("force %s %s", c->name, c->on ? "on" : "off");
			nanosleep(&gap, NULL);
		}
	} else {
		note("detect %s", c->name);
		agent("force %s detect", c->name);
		c->on = false;
	}
	pump(200 + rnd(1500));
	log_outputs();
}

/* ---- Other actions -------------------------------------------------------- */

static bool
got_frame(struct win *w, int ms);

static void
key_combo(uint32_t mod1, uint32_t mod2, uint32_t key)
{
	if (mod1)
		harness_key(s.h, mod1, true);
	if (mod2)
		harness_key(s.h, mod2, true);
	harness_key(s.h, key, true);
	harness_key(s.h, key, false);
	if (mod2)
		harness_key(s.h, mod2, false);
	if (mod1)
		harness_key(s.h, mod1, false);
}

static void
pointer_over(bool hide)
{
	struct win *w = win_random();
	const struct harness_window_info *info;

	if (!w)
		return;
	info = harness_window_info(&w->info);
	if (!info->known || info->width <= 0)
		return;
	harness_move_pointer_absolute(s.h, info->x + rnd(info->width),
				      info->y + rnd(info->height));
	pump(20);
	note("pointer over %d at %d,%d %dx%d, %s", w->id, info->x, info->y,
	     info->width, info->height, hide ? "hidden" : "shown");
	if (!s.h->pointer_focus)
		return;
	if (hide) {
		wl_pointer_set_cursor(s.h->pointer, s.h->pointer_enter_serial,
				      NULL, 0, 0);
	} else {
		int size = rnd(4) ? 24 : 8 + rnd(300);

		buf_free(&s.cursor_buf);
		buf_shm(&s.cursor_buf, size, size, 0xffffffff, 0);
		wl_surface_attach(s.cursor, s.cursor_buf.wl, 0, 0);
		wl_surface_damage_buffer(s.cursor, 0, 0, size, size);
		wl_surface_commit(s.cursor);
		wl_pointer_set_cursor(s.h->pointer, s.h->pointer_enter_serial,
				      s.cursor, size / 2, size / 2);
	}
}

static bool
wanted(const char *name)
{
	char list[520];

	if (!s.only[0])
		return true;
	snprintf(list, sizeof list, ",%s,", s.only);
	char key[64];

	snprintf(key, sizeof key, ",%s,", name);
	return strstr(list, key) != NULL;
}

static void
act(void)
{
	static const struct {
		const char *name;
		int weight;
	} table[] = {
		{ "monitor", 12 }, { "window", 14 }, { "close", 7 },
		{ "fullscreen", 6 }, { "maximize", 4 }, { "pointer-hide", 12 },
		{ "pointer-show", 6 }, { "magnifier", 3 }, { "expo", 3 },
		{ "blank", 2 }, { "vt", 2 }, { "burst", 6 },
	};
	int total = 0, pick;
	const char *name = NULL;

	for (size_t i = 0; i < sizeof table / sizeof table[0]; i++)
		if (wanted(table[i].name) &&
		    (strcmp(table[i].name, "monitor") != 0 ||
		     (s.cmd_fd >= 0 && s.n_connectors)) &&
		    (strcmp(table[i].name, "vt") != 0 || s.cmd_fd >= 0))
			total += table[i].weight;
	if (!total)
		return;
	pick = rnd(total);
	for (size_t i = 0; i < sizeof table / sizeof table[0]; i++) {
		if (!wanted(table[i].name) ||
		    (strcmp(table[i].name, "monitor") == 0 &&
		     (s.cmd_fd < 0 || !s.n_connectors)) ||
		    (strcmp(table[i].name, "vt") == 0 && s.cmd_fd < 0))
			continue;
		if (pick < table[i].weight) {
			name = table[i].name;
			break;
		}
		pick -= table[i].weight;
	}

	if (strcmp(name, "monitor") == 0) {
		monitor_action();
	} else if (strcmp(name, "window") == 0) {
		int kind = rnd(10);

		note("window");
		win_create(kind < 3 ? WIN_DMABUF
			   : kind < 5 ? WIN_DMABUF_ALPHA
			   : kind < 7 ? WIN_SUBSURFACE
				      : WIN_SMALL_SHM);
	} else if (strcmp(name, "close") == 0) {
		struct win *w = win_random();

		if (w) {
			note("close %d", w->id);
			win_destroy(w);
		}
	} else if (strcmp(name, "fullscreen") == 0) {
		struct win *w = win_random();

		if (w) {
			w->fullscreen = !w->fullscreen;
			note("fullscreen %d %s", w->id, w->fullscreen ? "on" : "off");
			if (w->fullscreen)
				xdg_toplevel_set_fullscreen(w->toplevel, NULL);
			else
				xdg_toplevel_unset_fullscreen(w->toplevel);
		}
	} else if (strcmp(name, "maximize") == 0) {
		struct win *w = win_random();

		if (w) {
			w->maximized = !w->maximized;
			note("maximize %d %s", w->id, w->maximized ? "on" : "off");
			if (w->maximized)
				xdg_toplevel_set_maximized(w->toplevel);
			else
				xdg_toplevel_unset_maximized(w->toplevel);
		}
	} else if (strcmp(name, "pointer-hide") == 0) {
		pointer_over(true);
	} else if (strcmp(name, "pointer-show") == 0) {
		pointer_over(false);
	} else if (strcmp(name, "magnifier") == 0) {
		s.magnifier = !s.magnifier;
		note("magnifier %s", s.magnifier ? "on" : "off");
		key_combo(KEY_LEFTMETA, KEY_LEFTALT, KEY_8);
	} else if (strcmp(name, "expo") == 0) {
		s.expo = !s.expo;
		note("expo %s", s.expo ? "on" : "off");
		if (s.expo)
			key_combo(KEY_LEFTMETA, 0, KEY_E);
		else
			key_combo(0, 0, KEY_ESC);
	} else if (strcmp(name, "blank") == 0) {
		note("blank");
		harness_set_setting(s.h, "org.mate.power-manager",
				    "sleep-display-ac", "1");
		pump(1500 + rnd(2500));
		key_combo(0, 0, KEY_LEFTSHIFT);
		harness_set_setting(s.h, "org.mate.power-manager",
				    "sleep-display-ac", "0");
		note("  woken");
		double woke = elapsed();
		bool any = false;

		for (int round = 0; round < 10 && !any; round++)
			for (int i = 0; i < MAX_WINDOWS && !any; i++)
				if (s.wins[i].used)
					any = got_frame(&s.wins[i], 300);
		if (any)
			note("  first frame %.0f ms after the key", (elapsed() - woke) * 1000);
		else if (s.next_id)
			note("WAKE: no window got a frame in 3 s after a key woke the outputs");
	} else if (strcmp(name, "vt") == 0) {
		int away = rnd(2000);

		note("vt away %d ms", away);
		agent("vt 2");
		pump(away);
		agent("vt 8");
		pump(300);
	} else if (strcmp(name, "burst") == 0) {
		int n = 5 + rnd(60);

		note("burst %d commits", n);
		for (int i = 0; i < n; i++) {
			struct win *w = win_random();

			if (w)
				win_draw(w);
		}
	}
}

static void
frame_done(void *data, struct wl_callback *cb, uint32_t time)
{
	*(bool *)data = true;
	wl_callback_destroy(cb);
}

static const struct wl_callback_listener frame_listener = { frame_done };

static bool
got_frame(struct win *w, int ms)
{
	bool done = false;
	struct wl_callback *cb = wl_surface_frame(w->surface);

	wl_callback_add_listener(cb, &frame_listener, &done);
	win_draw(w);
	for (int i = 0; i < ms / 5 && !done; i++)
		pump(5);
	if (!done)
		wl_callback_destroy(cb);
	return done;
}

static void
liveness(void)
{
	struct win *w = win_random();
	const struct harness_window_info *info;

	if (!w || got_frame(w, 5000))
		return;
	info = harness_window_info(&w->info);
	note("NO FRAME for window %d %s: known %d at %d,%d %dx%d layer %d workspace %d state %#x",
	     w->id, win_kind_names[w->kind], info->known, info->x, info->y,
	     info->width, info->height, info->layer, info->workspace,
	     info->state);
	log_outputs();
	for (int i = 0; i < MAX_WINDOWS; i++)
		if (s.wins[i].used && &s.wins[i] != w && got_frame(&s.wins[i], 5000)) {
			note("  window %d still gets frames", s.wins[i].id);
			return;
		}
	note("STALLED: no window gets frames");
	fprintf(stderr, "hw-soak: frames stalled at step %lu, seed %u\n",
		s.steps, s.seed);
	exit(3);
}

/* ---- Setup ---------------------------------------------------------------- */

static void
dmabuf_format(void *data, struct zwp_linux_dmabuf_v1 *d, uint32_t format)
{
}

static void
dmabuf_modifier(void *data, struct zwp_linux_dmabuf_v1 *d, uint32_t format,
		uint32_t hi, uint32_t lo)
{
	int i = format == DRM_FORMAT_ARGB8888 ? 1
		: format == DRM_FORMAT_XRGB8888 ? 0
						: -1;
	uint64_t mod = (uint64_t)hi << 32 | lo;

	if (i < 0 || mod == DRM_FORMAT_MOD_INVALID || s.n_mods[i] >= 64)
		return;
	s.mods[i][s.n_mods[i]++] = mod;
}

static const struct zwp_linux_dmabuf_v1_listener dmabuf_listener = {
	dmabuf_format, dmabuf_modifier
};

static void
global(void *data, struct wl_registry *registry, uint32_t name,
       const char *interface, uint32_t version)
{
	if (strcmp(interface, wl_subcompositor_interface.name) == 0)
		s.subcompositor = wl_registry_bind(registry, name,
						   &wl_subcompositor_interface, 1);
	else if (strcmp(interface, zwp_linux_dmabuf_v1_interface.name) == 0)
	{
		s.dmabuf = wl_registry_bind(registry, name,
					    &zwp_linux_dmabuf_v1_interface, 3);
		zwp_linux_dmabuf_v1_add_listener(s.dmabuf, &dmabuf_listener,
						 NULL);
	}
}

static void
global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
}

static const struct wl_registry_listener registry_listener = { global,
							       global_remove };

static void
open_gbm(void)
{
	glob_t g;
	int fd = -1;

	if (glob("/dev/dri/renderD*", 0, NULL, &g) == 0) {
		fd = open(g.gl_pathv[0], O_RDWR | O_CLOEXEC);
		globfree(&g);
	}
	CHECK(fd >= 0, "no render node");
	s.gbm = gbm_create_device(fd);
	CHECK(s.gbm, "gbm_create_device");
}

static void
parse_connectors(void)
{
	const char *list = getenv("HW_CONNECTORS") ? getenv("HW_CONNECTORS")
						   : "HDMI-A-1";
	char copy[256], *save = NULL;

	snprintf(copy, sizeof copy, "%s", list);
	for (char *t = strtok_r(copy, ",", &save);
	     t && s.n_connectors < MAX_CONNECTORS;
	     t = strtok_r(NULL, ",", &save))
		snprintf(s.connectors[s.n_connectors++].name,
			 sizeof s.connectors[0].name, "%s", t);
}

int
main(int argc, char **argv)
{
	double seconds = getenv("HW_SECONDS") ? atof(getenv("HW_SECONDS")) : 300;
	char path[600];

	signal(SIGPIPE, SIG_IGN);
	s.seed = getenv("HW_SEED") ? (unsigned)strtoul(getenv("HW_SEED"), NULL, 10)
				   : (unsigned)time(NULL);
	srand(s.seed);
	s.dir = getenv("HW_DIR");
	snprintf(s.internal, sizeof s.internal, "%s",
		 getenv("HW_INTERNAL") ? getenv("HW_INTERNAL") : "eDP-1");
	snprintf(s.only, sizeof s.only, "%s",
		 getenv("HW_ACTIONS") ? getenv("HW_ACTIONS") : "");
	snprintf(path, sizeof path, "%s/actions.log", s.dir ? s.dir : ".");
	s.log = fopen(path, "a");
	CHECK(s.log, "opening %s", path);
	clock_gettime(CLOCK_MONOTONIC, &s.t0);
	parse_connectors();
	note("seed %u, %.0f s, connectors %s", s.seed, seconds,
	     getenv("HW_CONNECTORS") ? getenv("HW_CONNECTORS") : "HDMI-A-1");

	setenv("POLO_TEST_BACKEND", "drm", 1);
	s.h = harness_start(argc, argv);
	wl_registry_add_listener(wl_display_get_registry(s.h->display),
				 &registry_listener, NULL);
	harness_roundtrip(s.h);
	harness_roundtrip(s.h);
	CHECK(s.subcompositor && s.dmabuf, "no wl_subcompositor or dmabuf");
	open_gbm();
	s.cursor = wl_compositor_create_surface(s.h->compositor);
	agent_open();
	note("polo up, agent %s, %d XRGB and %d ARGB modifiers",
	     s.cmd_fd >= 0 ? "connected" : "absent", s.n_mods[0], s.n_mods[1]);
	log_outputs();

	if (getenv("HW_SCENARIO") && strcmp(getenv("HW_SCENARIO"), "replug") == 0 &&
	    s.cmd_fd >= 0 && s.n_connectors) {
		struct connector *c = &s.connectors[0];
		int cycles = 0, lost = 0, stayed_lost = 0;

		win_create(WIN_DMABUF);
		settle_windows();
		c->edid = "1080p";
		{
			uint8_t edid[256];
			char path[600];
			size_t n = hw_edid_build(HW_EDID_1080P, 77, edid);
			FILE *f;

			snprintf(path, sizeof path, "%s/edid-%s.bin", s.dir, c->name);
			f = fopen(path, "wb");
			CHECK(f && fwrite(edid, 1, n, f) == n, "writing %s", path);
			fclose(f);
			agent("edid %s %s", c->name, path);
		}
		agent("force %s on", c->name);
		pump(2500);
		log_outputs();
		while (elapsed() < seconds) {
			int pairs = 1 + rnd(6);

			cycles++;
			note("replug %s, %d off/on pairs", c->name, pairs);
			for (int k = 0; k < pairs; k++) {
				struct timespec t = { 0, rnd(16) * 1000000L };

				agent("force %s off", c->name);
				nanosleep(&t, NULL);
				t.tv_nsec = rnd(16) * 1000000L;
				agent("force %s on", c->name);
				nanosleep(&t, NULL);
			}
			for (int i = 0; i < 60; i++) {
				win_draw(&s.wins[0]);
				pump(50);
			}
			const struct harness_output_state *o =
				harness_output_state(s.h, c->name);

			if (!o || !o->enabled) {
				lost++;
				note("LOST: %s is connected but Polo has no output for it", c->name);
				pump(3000);
				o = harness_output_state(s.h, c->name);
				if (!o || !o->enabled) {
					stayed_lost++;
					note("  still none 3 s later");
				} else {
					note("  back by itself");
				}
			}
			log_outputs();
			liveness();
		}
		note("replug: %d cycles, lost %d, stayed lost %d", cycles, lost, stayed_lost);
		seconds = 0;
	}

	if (getenv("HW_SCENARIO") && strcmp(getenv("HW_SCENARIO"), "swap") == 0 &&
	    s.cmd_fd >= 0 && s.n_connectors) {
		struct connector *c = &s.connectors[0];

		win_create(WIN_DMABUF);
		win_create(WIN_SMALL_SHM);
		settle_windows();
		set_edid(c);
		note("scenario swap: plug %s edid %s", c->name, c->edid);
		agent("force %s on", c->name);
		c->on = true;
		pump(2000);
		log_outputs();
		while (elapsed() < seconds) {
			s.steps++;
			set_edid(c);
			note("swap %s edid %s", c->name, c->edid);
			agent("force %s off", c->name);
			agent("force %s on", c->name);
			for (int i = 0; i < 20; i++) {
				settle_windows();
				for (int j = 0; j < MAX_WINDOWS; j++)
					if (s.wins[j].used)
						win_draw(&s.wins[j]);
				pump(50);
			}
			log_outputs();
			liveness();
		}
		seconds = 0;
	}

	while (elapsed() < seconds) {
		s.steps++;
		act();
		settle_windows();
		for (int i = 0; i < MAX_WINDOWS; i++)
			if (s.wins[i].used && rnd(2))
				win_draw(&s.wins[i]);
		pump(rnd(120));
		if (s.steps % 10 == 0)
			liveness();
	}

	note("done after %lu steps", s.steps);
	for (int i = 0; i < s.n_connectors; i++)
		if (s.connectors[i].on)
			agent("force %s detect", s.connectors[i].name);
	for (int i = 0; i < MAX_WINDOWS; i++)
		if (s.wins[i].used)
			win_destroy(&s.wins[i]);
	pump(300);
	CHECK(harness_stop(s.h) == 0, "polo did not stop cleanly");
	note("polo stopped cleanly");
	return 0;
}
