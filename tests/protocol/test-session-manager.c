/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "harness.h"
#include "mate-session-manager-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

struct component {
	struct mate_session_component_v1 *proxy;
	int started, failed, connected, mapped, exited, killed;
	unsigned pid;
	unsigned trust;
	unsigned failure;
	int status;
	char reason[256];
};

static struct mate_session_manager_v1 *manager;
static unsigned capabilities;
static int ready;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *wm_base;

static void
component_started(void *data, struct mate_session_component_v1 *c, uint32_t pid,
		  uint32_t trust, const char *reason)
{
	struct component *comp = data;

	comp->started = 1;
	comp->pid = pid;
	comp->trust = trust;
	snprintf(comp->reason, sizeof comp->reason, "%s", reason);
}

static void
component_failed(void *data, struct mate_session_component_v1 *c,
		 uint32_t failure, const char *message)
{
	struct component *comp = data;

	comp->failed = 1;
	comp->failure = failure;
	snprintf(comp->reason, sizeof comp->reason, "%s", message);
}

static void
component_connected(void *data, struct mate_session_component_v1 *c)
{
	((struct component *)data)->connected = 1;
}

static void
component_mapped(void *data, struct mate_session_component_v1 *c)
{
	((struct component *)data)->mapped = 1;
}

static void
component_exited(void *data, struct mate_session_component_v1 *c,
		 int32_t status)
{
	struct component *comp = data;

	comp->exited = 1;
	comp->status = status;
}

static void
component_killed(void *data, struct mate_session_component_v1 *c,
		 int32_t signal)
{
	struct component *comp = data;

	comp->killed = 1;
	comp->status = signal;
}

static const struct mate_session_component_v1_listener component_listener = {
	component_started, component_failed, component_connected,
	component_mapped,  component_exited, component_killed,
};

static void
manager_capabilities(void *data, struct mate_session_manager_v1 *m,
		     uint32_t caps)
{
	capabilities = caps;
}

static void
manager_ready(void *data, struct mate_session_manager_v1 *m)
{
	ready = 1;
}

static void
manager_x11_ready(void *data, struct mate_session_manager_v1 *m,
		  const char *display)
{
}

static void
manager_x11_unavailable(void *data, struct mate_session_manager_v1 *m,
			uint32_t reason)
{
}

static void
manager_action(void *data, struct mate_session_manager_v1 *m, uint32_t action,
	       uint32_t mode)
{
}

static void
manager_ending(void *data, struct mate_session_manager_v1 *m)
{
}

static const struct mate_session_manager_v1_listener manager_listener = {
	manager_capabilities,    manager_ready,  manager_x11_ready,
	manager_x11_unavailable, manager_action, manager_ending,
};

static void
global(void *data, struct wl_registry *registry, uint32_t name,
       const char *interface, uint32_t version)
{
	int *seen = data;

	if (strcmp(interface, mate_session_manager_v1_interface.name) == 0) {
		*seen = 1;
		if (!manager) {
			manager = wl_registry_bind(
				registry, name,
				&mate_session_manager_v1_interface, 1);
		}
	} else if (strcmp(interface, wl_compositor_interface.name) == 0) {
		compositor = wl_registry_bind(registry, name,
					      &wl_compositor_interface, 4);
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	} else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
		wm_base = wl_registry_bind(registry, name,
					   &xdg_wm_base_interface, 1);
	}
}

static void
global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
}

static const struct wl_registry_listener registry_listener = { global,
							       global_remove };

static void
wait_for(struct wl_display *display, int *flag)
{
	for (int i = 0; i < 500 && !*flag; i++) {
		struct pollfd pfd = { wl_display_get_fd(display), POLLIN, 0 };

		wl_display_flush(display);
		if (poll(&pfd, 1, 20) > 0)
			wl_display_dispatch(display);
		else
			wl_display_dispatch_pending(display);
	}
}

static struct component *
launch(struct wl_display *display, const char *const *argv, const char *id,
       const char *path, uint32_t flags)
{
	struct component *comp = calloc(1, sizeof *comp);

	comp->proxy = mate_session_manager_v1_create_component(manager);
	mate_session_component_v1_add_listener(comp->proxy, &component_listener,
					       comp);
	if (path)
		mate_session_component_v1_set_desktop_entry(comp->proxy, id,
							    path);
	for (int i = 0; argv[i]; i++)
		mate_session_component_v1_add_argument(comp->proxy, argv[i]);
	mate_session_component_v1_set_flags(comp->proxy, flags);
	mate_session_component_v1_start(comp->proxy);
	wl_display_roundtrip(display);
	return comp;
}

static void
write_entry(const char *dir, const char *name, const char *exec)
{
	char path[512];
	FILE *f;

	snprintf(path, sizeof path, "%s/%s", dir, name);
	f = fopen(path, "w");
	CHECK(f, "cannot write %s", path);
	fprintf(f, "[Desktop Entry]\nType=Application\nName=%s\nExec=%s\n",
		name, exec);
	fclose(f);
}

static void
wm_base_ping(void *data, struct xdg_wm_base *base, uint32_t serial)
{
	xdg_wm_base_pong(base, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = { wm_base_ping };

static void
surface_configure(void *data, struct xdg_surface *surface, uint32_t serial)
{
	xdg_surface_ack_configure(surface, serial);
	*(int *)data = 1;
}

static const struct xdg_surface_listener surface_listener = {
	surface_configure
};

static int
run_window(void)
{
	struct wl_display *display = wl_display_connect(NULL);
	struct wl_registry *registry;
	struct wl_surface *surface;
	struct xdg_surface *xdg;
	struct wl_shm_pool *pool;
	struct wl_buffer *buffer;
	int seen = 0, configured = 0;
	int fd = memfd_create("window", MFD_CLOEXEC);

	if (!display || fd < 0)
		return 1;
	registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_listener, &seen);
	wl_display_roundtrip(display);
	if (!compositor || !shm || !wm_base)
		return 1;
	xdg_wm_base_add_listener(wm_base, &wm_base_listener, NULL);
	surface = wl_compositor_create_surface(compositor);
	xdg = xdg_wm_base_get_xdg_surface(wm_base, surface);
	xdg_surface_add_listener(xdg, &surface_listener, &configured);
	xdg_toplevel_set_title(xdg_surface_get_toplevel(xdg), "component");
	wl_surface_commit(surface);
	while (!configured && wl_display_dispatch(display) != -1)
		;
	if (ftruncate(fd, 64 * 64 * 4) < 0)
		return 1;
	pool = wl_shm_create_pool(shm, fd, 64 * 64 * 4);
	buffer = wl_shm_pool_create_buffer(pool, 0, 64, 64, 64 * 4,
					   WL_SHM_FORMAT_XRGB8888);
	wl_surface_attach(surface, buffer, 0, 0);
	wl_surface_commit(surface);
	while (wl_display_dispatch(display) != -1)
		;
	return 0;
}

static int
run_session_manager(const char *out_path, const char *dir, const char *self)
{
	struct wl_display *display = wl_display_connect(NULL);
	struct wl_registry *registry;
	struct component *comp;
	char path[512];
	int seen = 0;
	FILE *out;

	if (!display)
		return 1;
	out = fopen(out_path, "w");
	if (!out)
		return 1;
	registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_listener, &seen);
	wl_display_roundtrip(display);
	if (!manager) {
		fprintf(out, "nomanager\ndone\n");
		fclose(out);
		return 1;
	}
	mate_session_manager_v1_add_listener(manager, &manager_listener, NULL);
	wl_display_roundtrip(display);
	fprintf(out, "caps %u ready %d\n", capabilities, ready);

	comp = launch(display,
		      (const char *const[]){ "/bin/sh", "-c", "exit 3", NULL },
		      NULL, NULL, 0);
	wait_for(display, &comp->exited);
	fprintf(out, "noentry trust=%u exited=%d status=%d reason=%s\n",
		comp->trust, comp->exited, comp->status, comp->reason);

	write_entry(dir, "sm-listed.desktop", "sh -c \"exit 0\"");
	snprintf(path, sizeof path, "%s/sm-listed.desktop", dir);
	comp = launch(display,
		      (const char *const[]){ "sh", "-c", "exit 0", NULL },
		      "sm-listed.desktop", path, 0);
	wait_for(display, &comp->exited);
	fprintf(out, "listed trust=%u exited=%d status=%d reason=%s\n",
		comp->trust, comp->exited, comp->status, comp->reason);

	comp = launch(display,
		      (const char *const[]){ "sh", "-c", "exit 5", NULL },
		      "sm-listed.desktop", path, 0);
	wait_for(display, &comp->exited);
	fprintf(out, "mismatch trust=%u status=%d reason=%s\n", comp->trust,
		comp->status, comp->reason);

	write_entry(dir, "sm-plain.desktop", "true");
	snprintf(path, sizeof path, "%s/sm-plain.desktop", dir);
	comp = launch(display, (const char *const[]){ "true", NULL },
		      "sm-plain.desktop", path,
		      MATE_SESSION_COMPONENT_V1_FLAGS_REQUIRED);
	wait_for(display, &comp->exited);
	fprintf(out, "fakerequired trust=%u reason=%s\n", comp->trust,
		comp->reason);

	comp = launch(
		display,
		(const char *const[]){ "/nonexistent/polo-sm-test", NULL },
		NULL, NULL, 0);
	wait_for(display, &comp->failed);
	fprintf(out, "missing failed=%d failure=%u\n", comp->failed,
		comp->failure);

	comp = launch(display, (const char *const[]){ self, "--window", NULL },
		      NULL, NULL, 0);
	wait_for(display, &comp->mapped);
	fprintf(out, "window started=%d connected=%d mapped=%d\n",
		comp->started, comp->connected, comp->mapped);
	mate_session_component_v1_terminate(
		comp->proxy, MATE_SESSION_COMPONENT_V1_SIGNAL_TERMINATE);
	wait_for(display, &comp->killed);
	fprintf(out, "terminated killed=%d signal=%d\n", comp->killed,
		comp->status);

	mate_session_manager_v1_set_phase(
		manager, MATE_SESSION_MANAGER_V1_PHASE_RUNNING);
	wl_display_roundtrip(display);
	fprintf(out, "done\n");
	fclose(out);
	while (wl_display_dispatch(display) != -1)
		;
	return 0;
}

static int
sees_manager(struct wl_display *display)
{
	struct wl_registry *registry = wl_display_get_registry(display);
	int seen = 0;
	struct mate_session_manager_v1 *saved = manager;

	manager = (struct mate_session_manager_v1 *)1;
	wl_registry_add_listener(registry, &registry_listener, &seen);
	wl_display_roundtrip(display);
	manager = saved;
	wl_registry_destroy(registry);
	return seen;
}

static char *
read_result(const char *path)
{
	static char text[4096];

	for (int i = 0; i < 600; i++) {
		FILE *f = fopen(path, "r");

		if (f) {
			size_t n = fread(text, 1, sizeof text - 1, f);

			fclose(f);
			text[n] = '\0';
			if (strstr(text, "done\n"))
				return text;
		}
		usleep(50000);
	}
	return text;
}

static int
file_has(const char *path, const char *needle)
{
	char buffer[2048];
	FILE *f = fopen(path, "r");
	int found = 0;

	if (!f)
		return 0;
	while (!found && fgets(buffer, sizeof buffer, f))
		found = strstr(buffer, needle) != NULL;
	fclose(f);
	return found;
}

static const char *
line(const char *text, const char *key)
{
	static char found[512];
	const char *start = strstr(text, key);
	size_t n;

	if (!start)
		return "";
	n = strcspn(start, "\n");
	if (n >= sizeof found)
		n = sizeof found - 1;
	memcpy(found, start, n);
	found[n] = '\0';
	return found;
}

int
main(int argc, char **argv)
{
	char self[512], out_path[256], dir[] = "/tmp/polo-sm-test-XXXXXX";
	char command[1400];
	char log_path[300];
	struct harness *h;
	const char *text;
	ssize_t n;

	if (argc == 2 && strcmp(argv[1], "--window") == 0)
		return run_window();
	if (argc == 5 && strcmp(argv[1], "--sm") == 0)
		return run_session_manager(argv[2], argv[3], argv[4]);
	CHECK(argc >= 2, "usage: %s POLO", argv[0]);

	if (!getenv("POLO_TEST_PRIVATE_BUS")) {
		setenv("POLO_TEST_PRIVATE_BUS", "1", 1);
		execlp("dbus-run-session", "dbus-run-session", "--", "sh", "-c",
		       "DBUS_SYSTEM_BUS_ADDRESS=\"$DBUS_SESSION_BUS_ADDRESS\" "
		       "exec \"$@\"",
		       "sh", argv[0], argv[1], (char *)NULL);
		printf("no dbus-run-session, skipping\n");
		return 77;
	}

	n = readlink("/proc/self/exe", self, sizeof self - 1);
	CHECK(n > 0, "cannot find this test's executable");
	self[n] = '\0';
	CHECK(mkdtemp(dir), "cannot make %s", dir);
	snprintf(out_path, sizeof out_path, "%s/result.txt", dir);
	snprintf(command, sizeof command, "%s --sm %s %s %s", self, out_path,
		 dir, self);
	setenv("POLO_TEST_SESSION_MANAGER", command, 1);
	snprintf(log_path, sizeof log_path, "%s/polo.log", dir);
	setenv("POLO_TEST_LOG", log_path, 1);
	setenv("POLO_TEST_TRUST", "deny", 1);
	setenv("POLO_XWAYLAND", "off", 1);
	setenv("POLO_TEST_SETTINGS",
	       "org.mate.polo.session/trusted-components=['sh']", 1);

	h = harness_start(argc, argv);
	CHECK(!sees_manager(h->display),
	      "a client that is not the session manager sees the global");

	text = read_result(out_path);
	printf("%s", text);
	CHECK(strstr(text, "done\n"), "the session manager did not finish");
	CHECK(!strstr(text, "nomanager"),
	      "the session manager was not offered the global");
	CHECK(strstr(text, "ready 1"), "no compositor_ready: %s",
	      line(text, "caps"));
	CHECK(strstr(line(text, "noentry"), "trust=0 exited=1 status=3") &&
		      strstr(line(text, "noentry"), "no desktop entry"),
	      "a launch without an entry: %s", line(text, "noentry"));
	CHECK(strstr(line(text, "listed"), "exited=1 status=0"),
	      "the listed launch did not run: %s", line(text, "listed"));
	if (access("/usr/bin/sh", F_OK) == 0 || access("/bin/sh", F_OK) == 0)
		CHECK(strstr(line(text, "listed"), "trust=1"),
		      "a listed root-owned program was not trusted: %s",
		      line(text, "listed"));
	CHECK(strstr(line(text, "mismatch"), "trust=0") &&
		      strstr(line(text, "mismatch"), "differs"),
	      "a command line that differs from its entry: %s",
	      line(text, "mismatch"));
	CHECK(strstr(line(text, "fakerequired"), "trust=0"),
	      "a launch flagged required without being required was trusted: "
	      "%s",
	      line(text, "fakerequired"));
	CHECK(strstr(line(text, "missing"), "failed=1 failure=0"),
	      "a missing program: %s", line(text, "missing"));
	CHECK(strstr(line(text, "window"), "started=1 connected=1 mapped=1"),
	      "a component's window: %s", line(text, "window"));
	CHECK(strstr(line(text, "terminated"), "killed=1 signal=15"),
	      "terminate: %s", line(text, "terminated"));

	CHECK(harness_stop(h) == 0, "polo did not stop cleanly");
	CHECK(!file_has(log_path, "assertion"),
	      "Polo logged a failed assertion, see %s", log_path);
	snprintf(command, sizeof command, "rm -rf '%s'", dir);
	if (system(command) != 0)
		fprintf(stderr, "could not remove %s\n", dir);
	return 0;
}
