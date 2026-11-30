/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

namespace Polo {
    public class SessionManagerBridge : GLib.Object {
        public const uint CAPABILITY_LAUNCH = 1;
        public const uint CAPABILITY_TRUST = 2;
        public const uint CAPABILITY_X11 = 4;
        public const uint CAPABILITY_ACTIONS = 8;

        public const uint ACTION_LOGOUT = 0;
        public const uint ACTION_SHUTDOWN_DIALOG = 7;
        public const uint MODE_NORMAL = 0;

        private const uint FLAG_REQUIRED = 1;
        private const uint FLAG_X11 = 2;
        private const uint UNTRUSTED = 0;
        private const uint TRUSTED = 1;
        private const uint FAILURE_NOT_FOUND = 0;
        private const uint FAILURE_NOT_EXECUTABLE = 1;
        private const uint FAILURE_X11_UNAVAILABLE = 2;
        private const uint FAILURE_OTHER = 4;
        private const uint SIGNAL_KILL = 1;
        private const uint PHASE_RUNNING = 5;
        private const uint X11_UNSUPPORTED = 0;
        private const uint X11_FAILED = 1;
        private const uint X11_LOST = 2;

        private class Launch {
            public GLib.Subprocess process;
            public int pid;
            public bool connected = false;
            public bool mapped = false;
        }

        private class Pending {
            public Backend.SessionComponent component;
            public string[] argv;
            public SpawnFlags flags;
            public string? reason;
        }

        public signal void ended ();

        private Backend.Server server;
        private unowned Backend.SessionManager manager;
        private Spawn spawn;
        private Shell.Desktop desktop;
        private Trust trust;
        private LaunchPolicy policy;
        private GLib.Subprocess? process = null;
        private GLib.HashTable<Backend.SessionComponent, Launch> launches =
            new GLib.HashTable<Backend.SessionComponent, Launch> (GLib.direct_hash, GLib.direct_equal);
        private GLib.GenericSet<Backend.SessionComponent> components =
            new GLib.GenericSet<Backend.SessionComponent> (GLib.direct_hash, GLib.direct_equal);
        private GLib.List<Pending> waiting_x11 = new GLib.List<Pending> ();
        private bool finished = false;

        public bool handles_actions {
            get { return !finished && manager.is_bound (); }
        }

        public SessionManagerBridge (Backend.Server server, Spawn spawn, Shell.Desktop desktop, Trust trust,
                                     LaunchPolicy policy) {
            this.server = server;
            this.manager = server.get_session_manager ();
            this.spawn = spawn;
            this.desktop = desktop;
            this.trust = trust;
            this.policy = policy;
            manager.bound.connect (on_bound);
            manager.unbound.connect (on_unbound);
            manager.component.connect (on_component);
            manager.phase.connect (on_phase);
            manager.end_session.connect (on_end_session);
            server.client_connected.connect (on_client_connected);
            desktop.client_mapped.connect (on_client_mapped);
            desktop.x11_ready.connect (on_x11_ready);
            desktop.x11_unavailable.connect (on_x11_unavailable);
        }

        public static string[]? resolve (string command) {
            string[] argv;
            try {
                GLib.Shell.parse_argv (command, out argv);
            } catch (GLib.ShellError e) {
                Logging.scope (LogDomain.POLO).warning ("cannot parse the session manager command: %s", e.message);
                return null;
            }
            if (CommandLine.test_mode) {
                return argv;
            }
            var pinned = Policy.TrustRules.pinned_argv (argv, false);
            if (pinned == null) {
                Logging.scope (LogDomain.POLO).warning (
                    "not using %s as the session manager: it is not a program owned by root",
                    argv.length > 0 ? argv[0] : command);
            }
            return pinned;
        }

        public void start (string[] argv) throws GLib.Error {
            var flags = SpawnFlags.TRUSTED;
            if (CommandLine.test_mode) {
                flags |= SpawnFlags.ANY_PROGRAM;
            }
            unowned Backend.Client? client;
            process = spawn.launch_component (argv, flags, null, null, null, out client);
            trust.session_manager_client = client;
            watch_session_manager.begin ();
        }

        public void request_action (uint action, uint mode) {
            if (handles_actions) {
                manager.send_action (action, mode);
            }
        }

        public void shutdown () {
            if (finished) {
                return;
            }
            finished = true;
            manager.send_ending ();
            manager.bound.disconnect (on_bound);
            manager.unbound.disconnect (on_unbound);
            manager.component.disconnect (on_component);
            manager.phase.disconnect (on_phase);
            manager.end_session.disconnect (on_end_session);
            server.client_connected.disconnect (on_client_connected);
            desktop.client_mapped.disconnect (on_client_mapped);
            desktop.x11_ready.disconnect (on_x11_ready);
            desktop.x11_unavailable.disconnect (on_x11_unavailable);
            foreach (var component in components.get_values ()) {
                component.start.disconnect (on_start);
                component.terminate.disconnect (on_terminate);
                component.destroyed.disconnect (on_destroyed);
            }
            components.remove_all ();
            launches.remove_all ();
            waiting_x11 = new GLib.List<Pending> ();
        }

        private async void watch_session_manager () {
            try {
                yield process.wait_async ();
            } catch (GLib.Error e) {
                return;
            }
            trust.session_manager_client = null;
            if (finished) {
                return;
            }
            Logging.scope (LogDomain.POLO).info ("the session manager exited; the session is over");
            ended ();
        }

        private void on_bound (Backend.Client client) {
            uint capabilities = CAPABILITY_LAUNCH | CAPABILITY_TRUST | CAPABILITY_ACTIONS;
            if (desktop.x11_supported) {
                capabilities |= CAPABILITY_X11;
            }
            manager.send_capabilities (capabilities);
            manager.send_ready ();
            if (desktop.x11_display != null) {
                manager.send_x11_ready (desktop.x11_display);
            } else if (!desktop.x11_supported || desktop.x11_failed) {
                manager.send_x11_unavailable (desktop.x11_supported ? X11_FAILED : X11_UNSUPPORTED);
            }
        }

        private void on_unbound () {
            if (!finished) {
                Logging.scope (LogDomain.POLO).info ("the session manager let go of %s", "mate_session_manager_v1");
            }
        }

        private void on_component (Backend.SessionComponent component) {
            components.add (component);
            component.start.connect (on_start);
            component.terminate.connect (on_terminate);
            component.destroyed.connect (on_destroyed);
        }

        private void on_phase (uint phase) {
            Logging.scope (LogDomain.POLO).info ("session manager phase %u", phase);
            if (phase == PHASE_RUNNING) {
                SessionEnv.register_with_display_manager ();
            }
        }

        private void on_end_session () {
            Logging.scope (LogDomain.POLO).info ("the session manager ended the session");
            ended ();
        }

        private void on_start (Backend.SessionComponent component) {
            string[] argv = component.get_argv ();
            string[] run = LaunchPolicy.copy_argv (argv);
            var flags = SpawnFlags.NONE;
            string? reason = null;
            unowned string? path = component.get_desktop_path ();
            unowned string? id = component.get_desktop_id ();
            AutostartApp? app = path != null ? AutostartApp.load (path) : null;
            if (app == null) {
                reason = path == null ? "it has no desktop entry" : "Polo cannot read %s".printf (path);
            } else if (id != null && id != app.id) {
                reason = "%s is not the desktop entry %s".printf (path, id);
            } else {
                if ((component.get_flags () & FLAG_REQUIRED) != 0) {
                    app.component = Autostart.required_component_of (app);
                }
                string[] entry = {};
                try {
                    entry = app.argv ();
                } catch (GLib.ShellError e) {
                    entry = {};
                }
                if (!same_argv (entry, argv)) {
                    reason = "its command line differs from %s".printf (path);
                } else {
                    try {
                        var decision = policy.decide (app, argv);
                        run = LaunchPolicy.copy_argv (decision.argv);
                        flags = decision.flags;
                        reason = decision.untrusted_reason;
                    } catch (GLib.ShellError e) {
                        reason = e.message;
                    }
                }
            }
            if ((component.get_flags () & FLAG_X11) != 0) {
                flags |= SpawnFlags.X11;
            }
            if (SpawnFlags.X11 in flags && desktop.x11_display == null) {
                if (desktop.x11_supported && !desktop.x11_failed) {
                    var pending = new Pending ();
                    pending.component = component;
                    pending.argv = LaunchPolicy.copy_argv (run);
                    pending.flags = flags;
                    pending.reason = reason;
                    waiting_x11.append (pending);
                    return;
                }
                component.send_failed (FAILURE_X11_UNAVAILABLE, "there is no X server");
                return;
            }
            launch (component, run, flags, reason);
        }

        private void launch (Backend.SessionComponent component, string[] argv, SpawnFlags flags, string? reason) {
            unowned LogScope log = Logging.scope (LogDomain.POLO);
            unowned Backend.Client? client;
            GLib.Subprocess launched;
            try {
                launched = spawn.launch_component (argv, flags, component.get_working_directory (),
                                                   component.get_environment (),
                                                   component.get_unset_environment (), out client);
            } catch (GLib.Error e) {
                uint failure = FAILURE_OTHER;
                if (e.matches (GLib.SpawnError.quark (), GLib.SpawnError.NOENT)) {
                    failure = FAILURE_NOT_FOUND;
                } else if (e.matches (GLib.SpawnError.quark (), GLib.SpawnError.ACCES) ||
                           e.matches (GLib.SpawnError.quark (), GLib.SpawnError.NOEXEC)) {
                    failure = FAILURE_NOT_EXECUTABLE;
                }
                log.warning ("cannot start %s for the session manager: %s", argv[0], e.message);
                component.send_failed (failure, e.message);
                return;
            }
            var record = new Launch ();
            record.process = launched;
            record.pid = int.parse (launched.get_identifier () ?? "0");
            launches.insert (component, record);
            bool trusted = SpawnFlags.TRUSTED in flags;
            if (!trusted) {
                log.info ("%s runs untrusted: %s", argv[0], reason ?? "it is not a listed component");
            }
            component.send_started ((uint) record.pid, trusted ? TRUSTED : UNTRUSTED,
                                    trusted ? "" : (reason ?? "it is not a listed component"));
            watch_component.begin (component, launched);
        }

        private async void watch_component (Backend.SessionComponent component, GLib.Subprocess launched) {
            try {
                yield launched.wait_async ();
            } catch (GLib.Error e) {
                return;
            }
            if (launches.lookup (component) == null) {
                return;
            }
            launches.remove (component);
            if (launched.get_if_signaled ()) {
                component.send_killed (launched.get_term_sig ());
            } else {
                component.send_exited (launched.get_exit_status ());
            }
        }

        private void on_terminate (Backend.SessionComponent component, uint signal) {
            var record = launches.lookup (component);
            if (record != null) {
                record.process.send_signal (signal == SIGNAL_KILL ? GLib.ProcessSignal.KILL
                                                                  : GLib.ProcessSignal.TERM);
            }
        }

        private void on_destroyed (Backend.SessionComponent component) {
            component.start.disconnect (on_start);
            component.terminate.disconnect (on_terminate);
            component.destroyed.disconnect (on_destroyed);
            launches.remove (component);
            components.remove (component);
        }

        private void on_client_connected (Backend.Client client) {
            int pid = client.get_pid ();
            launches.foreach ((component, record) => {
                if (record.pid == pid && !record.connected) {
                    record.connected = true;
                    component.send_connected ();
                }
            });
        }

        private void on_client_mapped (int pid) {
            launches.foreach ((component, record) => {
                if (record.pid != pid) {
                    return;
                }
                if (!record.connected) {
                    record.connected = true;
                    component.send_connected ();
                }
                if (!record.mapped) {
                    record.mapped = true;
                    component.send_mapped ();
                }
            });
        }

        private void on_x11_ready (string display) {
            if (manager.is_bound ()) {
                manager.send_x11_ready (display);
            }
            var pending = (owned) waiting_x11;
            waiting_x11 = new GLib.List<Pending> ();
            foreach (var item in pending) {
                if (components.contains (item.component)) {
                    launch (item.component, item.argv, item.flags, item.reason);
                }
            }
        }

        private void on_x11_unavailable (bool lost) {
            if (manager.is_bound ()) {
                manager.send_x11_unavailable (lost ? X11_LOST : X11_FAILED);
            }
            if (lost) {
                return;
            }
            foreach (var item in waiting_x11) {
                item.component.send_failed (FAILURE_X11_UNAVAILABLE, "the X server could not be started");
            }
            waiting_x11 = new GLib.List<Pending> ();
        }

        private static bool same_argv (string[] a, string[] b) {
            if (a.length != b.length) {
                return false;
            }
            for (int i = 0; i < a.length; i++) {
                if (a[i] != b[i]) {
                    return false;
                }
            }
            return true;
        }
    }
}
