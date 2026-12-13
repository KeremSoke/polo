/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

namespace Polo {
    public class SessionEnv : GLib.Object {
        private const int CALL_TIMEOUT_MS = 2000;
#if POLO_HAVE_SYSTEMD
        private const string SYSTEMD = "org.freedesktop.systemd1";
        private const string SYSTEMD_PATH = "/org/freedesktop/systemd1";
        private const string SYSTEMD_MANAGER = "org.freedesktop.systemd1.Manager";
        private const string SESSION_TARGET = "polo-session.target";
        private const string LOGIN1 = "org.freedesktop.login1";
        private const string LOGIN1_PATH = "/org/freedesktop/login1";
        private const string LOGIN1_MANAGER = "org.freedesktop.login1.Manager";
        private const string LOGIN1_SESSION = "org.freedesktop.login1.Session";
        private const int STOP_TIMEOUT_MS = 10000;
        private const int STOP_POLL_MS = 50;
#endif

        private const string[] PUBLISHED = {
            "XDG_CURRENT_DESKTOP", "XDG_SESSION_DESKTOP", "XDG_SESSION_TYPE", "DESKTOP_SESSION",
            "XDG_MENU_PREFIX", "MATE_DESKTOP_SESSION_ID", "DCONF_PROFILE", "QT_QPA_PLATFORM",
            "MOZ_ENABLE_WAYLAND", "WAYLAND_DISPLAY", "DISPLAY", "XAUTHORITY", "XCURSOR_THEME",
            "XCURSOR_SIZE", "GTK_MODULES", "XDG_CONFIG_DIRS",
        };

#if POLO_HAVE_SYSTEMD
        private string[] sent_to_systemd = {};
        private bool target_started = false;
#endif

        public static void set_fixed () {
            GLib.Environment.set_variable ("XDG_CURRENT_DESKTOP", "MATE", true);
            GLib.Environment.set_variable ("XDG_SESSION_DESKTOP", "mate", true);
            GLib.Environment.set_variable ("XDG_SESSION_TYPE", "wayland", true);
            GLib.Environment.set_variable ("DESKTOP_SESSION", "mate", true);
            GLib.Environment.set_variable ("XDG_MENU_PREFIX", "mate-", true);
            GLib.Environment.set_variable ("MATE_DESKTOP_SESSION_ID", "this-is-deprecated", true);
            GLib.Environment.set_variable ("QT_QPA_PLATFORM", "wayland;xcb", true);
            GLib.Environment.set_variable ("MOZ_ENABLE_WAYLAND", "1", true);
            GLib.Environment.unset_variable ("GDK_BACKEND");
            GLib.Environment.set_variable ("XDG_CONFIG_DIRS",
                                           config_dirs (GLib.Environment.get_variable ("XDG_CONFIG_DIRS")), true);
        }

        public static string config_dirs (string? current) {
            string? data_dir = GLib.Environment.get_variable ("POLO_DATA_DIR");
            string own = GLib.Path.build_filename (data_dir ?? Config.PKGDATADIR, "xdg");
            string rest = current != null && current != "" ? current : "/etc/xdg";
            foreach (unowned string dir in rest.split (":")) {
                if (dir == own) {
                    return rest;
                }
            }
            return own + ":" + rest;
        }

        public void publish (string socket_name) {
            GLib.Environment.set_variable ("WAYLAND_DISPLAY", socket_name, true);
            add_accessibility_module ();

            var activation = new GLib.VariantBuilder (new GLib.VariantType ("a{ss}"));
            string[] assignments = {};
            string[] names = {};
            foreach (unowned string name in PUBLISHED) {
                unowned string? value = GLib.Environment.get_variable (name);
                if (value != null) {
                    activation.add ("{ss}", name, value);
                    assignments += "%s=%s".printf (name, value);
                    names += name;
                }
            }

            try {
                var bus = GLib.Bus.get_sync (GLib.BusType.SESSION);
                bus.call_sync ("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                               "UpdateActivationEnvironment", new GLib.Variant ("(a{ss})", activation),
                               null, GLib.DBusCallFlags.NONE, CALL_TIMEOUT_MS);
#if POLO_HAVE_SYSTEMD
                bus.call_sync (SYSTEMD, SYSTEMD_PATH, SYSTEMD_MANAGER, "SetEnvironment",
                               new GLib.Variant ("(^as)", assignments), null,
                               GLib.DBusCallFlags.NO_AUTO_START, CALL_TIMEOUT_MS);
                sent_to_systemd = names;
                unit_call (bus, "StartUnit");
                target_started = true;
#endif
            } catch (GLib.Error e) {
                Logging.scope (LogDomain.POLO).info ("session environment: %s", e.message);
            }
        }

        public void withdraw () {
#if POLO_HAVE_SYSTEMD
            if (sent_to_systemd.length == 0) {
                return;
            }
            try {
                var bus = GLib.Bus.get_sync (GLib.BusType.SESSION);
                if (target_started) {
                    unit_call (bus, "StopUnit");
                }
                bus.call_sync (SYSTEMD, SYSTEMD_PATH, SYSTEMD_MANAGER, "UnsetEnvironment",
                               new GLib.Variant ("(^as)", sent_to_systemd), null,
                               GLib.DBusCallFlags.NO_AUTO_START, CALL_TIMEOUT_MS);
            } catch (GLib.Error e) {
                Logging.scope (LogDomain.POLO).info ("session environment: %s", e.message);
            }
            sent_to_systemd = {};
            target_started = false;
#endif
        }

        /* A session that crashed left the target active with its environment, and starting an
         * active target restarts nothing, so the portals would keep the dead session's display. */
        public static void stop_leftover_target () {
#if POLO_HAVE_SYSTEMD
            GLib.DBusConnection bus;
            try {
                bus = GLib.Bus.get_sync (GLib.BusType.SESSION);
            } catch (GLib.Error e) {
                return;
            }
            string state = target_state (bus);
            if (state == "inactive" || state == "failed" || other_graphical_session ()) {
                return;
            }
            Logging.scope (LogDomain.POLO).info ("stopping %s left %s by an earlier session", SESSION_TARGET,
                                                 state);
            try {
                unit_call (bus, "StopUnit");
            } catch (GLib.Error e) {
                Logging.scope (LogDomain.POLO).info ("session environment: %s", e.message);
                return;
            }
            int64 deadline = GLib.get_monotonic_time () + STOP_TIMEOUT_MS * 1000;
            while (state != "inactive" && state != "failed" && GLib.get_monotonic_time () < deadline) {
                GLib.Thread.usleep (STOP_POLL_MS * 1000);
                state = target_state (bus);
            }
#endif
        }

#if POLO_HAVE_SYSTEMD

        private static string target_state (GLib.DBusConnection bus) {
            try {
                var unit = bus.call_sync (SYSTEMD, SYSTEMD_PATH, SYSTEMD_MANAGER, "GetUnit",
                                          new GLib.Variant ("(s)", SESSION_TARGET), new GLib.VariantType ("(o)"),
                                          GLib.DBusCallFlags.NO_AUTO_START, CALL_TIMEOUT_MS);
                return property (bus, SYSTEMD, unit.get_child_value (0).get_string (),
                                 "org.freedesktop.systemd1.Unit", "ActiveState").get_string ();
            } catch (GLib.Error e) {
                return "inactive";
            }
        }

        private static bool other_graphical_session () {
            try {
                GLib.DBusConnection? system = system_bus ();
                if (system == null) {
                    return false;
                }
                string? own_id = GLib.Environment.get_variable ("XDG_SESSION_ID");
                string? own_path = null;
                try {
                    own_path = system.call_sync (LOGIN1, LOGIN1_PATH, LOGIN1_MANAGER, "GetSessionByPID",
                                                 new GLib.Variant ("(u)", (uint32) Posix.getpid ()),
                                                 new GLib.VariantType ("(o)"), GLib.DBusCallFlags.NONE,
                                                 CALL_TIMEOUT_MS).get_child_value (0).get_string ();
                } catch (GLib.Error e) {
                }
                var user = system.call_sync (LOGIN1, LOGIN1_PATH, LOGIN1_MANAGER, "GetUser",
                                             new GLib.Variant ("(u)", (uint32) Posix.getuid ()),
                                             new GLib.VariantType ("(o)"), GLib.DBusCallFlags.NONE,
                                             CALL_TIMEOUT_MS);
                var sessions = property (system, LOGIN1, user.get_child_value (0).get_string (),
                                         "org.freedesktop.login1.User", "Sessions");
                foreach (var session in sessions) {
                    string id = session.get_child_value (0).get_string ();
                    string path = session.get_child_value (1).get_string ();
                    if (id == own_id || path == own_path) {
                        continue;
                    }
                    string type = property (system, LOGIN1, path, LOGIN1_SESSION, "Type").get_string ();
                    if (type != "wayland" && type != "x11") {
                        continue;
                    }
                    if (property (system, LOGIN1, path, LOGIN1_SESSION, "State").get_string () != "closing") {
                        Logging.scope (LogDomain.POLO).info ("%s stays: graphical session %s is running",
                                                             SESSION_TARGET, id);
                        return true;
                    }
                }
            } catch (GLib.Error e) {
                Logging.scope (LogDomain.POLO).info ("logind sessions: %s", e.message);
            }
            return false;
        }

        private static GLib.DBusConnection? system_bus () throws GLib.Error {
            if (!CommandLine.test_mode) {
                return GLib.Bus.get_sync (GLib.BusType.SYSTEM);
            }
            string? address = GLib.Environment.get_variable ("POLO_TEST_SYSTEM_BUS");
            if (address == null) {
                return null;
            }
            return new GLib.DBusConnection.for_address_sync (
                address, GLib.DBusConnectionFlags.AUTHENTICATION_CLIENT |
                GLib.DBusConnectionFlags.MESSAGE_BUS_CONNECTION);
        }

        private static GLib.Variant property (GLib.DBusConnection bus, string name, string path, string iface,
                                              string property) throws GLib.Error {
            var reply = bus.call_sync (name, path, "org.freedesktop.DBus.Properties", "Get",
                                       new GLib.Variant ("(ss)", iface, property), new GLib.VariantType ("(v)"),
                                       GLib.DBusCallFlags.NO_AUTO_START, CALL_TIMEOUT_MS);
            return reply.get_child_value (0).get_variant ();
        }

        private static void unit_call (GLib.DBusConnection bus, string method) throws GLib.Error {
            bus.call_sync (SYSTEMD, SYSTEMD_PATH, SYSTEMD_MANAGER, method,
                           new GLib.Variant ("(ss)", SESSION_TARGET, "replace"), null,
                           GLib.DBusCallFlags.NO_AUTO_START, CALL_TIMEOUT_MS);
        }

        /* gsm_util_setenv (): for Polo and what it starts, D-Bus activation and
         * systemd's user manager. */
        public static void setenv (string name, string value) {
            GLib.Environment.set_variable (name, value, true);
            try {
                var bus = GLib.Bus.get_sync (GLib.BusType.SESSION);
                var activation = new GLib.VariantBuilder (new GLib.VariantType ("a{ss}"));
                activation.add ("{ss}", name, value);
                bus.call.begin ("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                                "UpdateActivationEnvironment", new GLib.Variant ("(a{ss})", activation), null,
                                GLib.DBusCallFlags.NONE, CALL_TIMEOUT_MS, null);
#if POLO_HAVE_SYSTEMD
                bus.call.begin (SYSTEMD, SYSTEMD_PATH, SYSTEMD_MANAGER, "SetEnvironment",
                                new GLib.Variant ("(^as)", new string[] { "%s=%s".printf (name, value) }), null,
                                GLib.DBusCallFlags.NO_AUTO_START, CALL_TIMEOUT_MS, null);
#endif
            } catch (GLib.Error e) {
                Logging.scope (LogDomain.POLO).info ("Setenv %s: %s", name, e.message);
            }
        }
#endif

        public static void register_with_display_manager () {
            try {
                var bus = GLib.Bus.get_sync (GLib.BusType.SYSTEM);
                bus.call_sync ("org.gnome.DisplayManager", "/org/gnome/DisplayManager/Manager",
                               "org.gnome.DisplayManager.Manager", "RegisterSession",
                               new GLib.Variant ("(@a{sv})", new GLib.Variant ("a{sv}", null)), null,
                               GLib.DBusCallFlags.NO_AUTO_START, CALL_TIMEOUT_MS);
            } catch (GLib.Error e) {
                Logging.scope (LogDomain.POLO).info ("display manager: %s", e.message);
            }
        }

        private static void add_accessibility_module () {
            const string MODULE = "gail:atk-bridge";
            var source = GLib.SettingsSchemaSource.get_default ();
            var schema = source != null ? source.lookup ("org.mate.interface", true) : null;
            if (schema == null || !new GLib.Settings.full (schema, null, null).get_boolean ("accessibility")) {
                return;
            }
            unowned string? modules = GLib.Environment.get_variable ("GTK_MODULES");
            if (modules == null || modules == "") {
                GLib.Environment.set_variable ("GTK_MODULES", MODULE, true);
            } else if (!(MODULE in modules.split (":"))) {
                GLib.Environment.set_variable ("GTK_MODULES", modules + ":" + MODULE, true);
            }
        }
    }
}
