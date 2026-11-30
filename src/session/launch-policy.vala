/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

namespace Polo {
    public class LaunchDecision : GLib.Object {
        public string[] argv;
        public SpawnFlags flags = SpawnFlags.NONE;
        public string? untrusted_reason = null;

        public bool trusted {
            get { return SpawnFlags.TRUSTED in flags; }
        }
    }

    public class LaunchPolicy : GLib.Object {
        private string[] trusted_components;
        private string[] x11_components;

        public LaunchPolicy (string[] trusted_components, string[] x11_components) {
            this.trusted_components = trusted_components;
            this.x11_components = x11_components;
        }

        public static LaunchPolicy from_settings () {
            var source = GLib.SettingsSchemaSource.get_default ();
            var schema = source != null ? source.lookup ("org.mate.polo.session", true) : null;
            if (schema == null) {
                return new LaunchPolicy ({}, {});
            }
            var settings = new GLib.Settings.full (schema, null, null);
            return new LaunchPolicy (settings.get_strv ("trusted-components"), settings.get_strv ("x11-components"));
        }

        public static string[] copy_argv (string[] argv) {
            var copy = new string[argv.length];
            for (int i = 0; i < argv.length; i++) {
                copy[i] = argv[i];
            }
            return copy;
        }

        public LaunchDecision decide (AutostartApp app, string[] argv) throws GLib.ShellError {
            unowned LogScope log = Logging.scope (LogDomain.POLO);
            var decision = new LaunchDecision ();
            decision.argv = copy_argv (argv);
            var source = system_copy (app) ?? app;
            if (source != app) {
                decision.argv = source.argv ();
            }
            bool system = Policy.TrustRules.system_file (source.path);
            if (wants_trust (app, source, decision.argv, system, out decision.untrusted_reason)) {
                var pinned = Policy.TrustRules.pinned_argv (decision.argv, system);
                if (pinned != null) {
                    decision.argv = (owned) pinned;
                    decision.flags = system ? SpawnFlags.TRUSTED : SpawnFlags.TRUSTED | SpawnFlags.VERIFY_CODE;
                } else {
                    decision.untrusted_reason = "%s is not a program owned by root".printf (decision.argv[0]);
                    log.warning ("not trusting %s: %s", app.id, decision.untrusted_reason);
                }
            }
            if (is_listed (app, decision.argv[0], x11_components)) {
                decision.flags |= SpawnFlags.X11;
            }
            return decision;
        }

        private AutostartApp? system_copy (AutostartApp app) {
            if (app.command == null || Policy.TrustRules.system_file (app.path)) {
                return null;
            }
            foreach (unowned string dir in Autostart.directories ()) {
                var path = GLib.Path.build_filename (dir, app.id);
                if (path == app.path || !Policy.TrustRules.system_file (path)) {
                    continue;
                }
                var system = AutostartApp.load (path);
                return system != null && system.command == app.command ? system : null;
            }
            return null;
        }

        private bool wants_trust (AutostartApp app, AutostartApp source, string[] argv, bool system,
                                  out string? reason) {
            reason = null;
            int index = Policy.TrustRules.program_index (argv);
            if (index >= argv.length) {
                reason = "it has no program";
                return false;
            }
            if (system) {
                if (app.required || is_listed (source, argv[index], trusted_components)) {
                    return true;
                }
                reason = "it is not a listed component";
                return false;
            }
            if (!app.required && !(GLib.Path.get_basename (argv[index]) in trusted_components)) {
                reason = "it is not a listed component";
                return false;
            }
            if (index > 0) {
                reason = "the user's own entry wraps its program in env";
                Logging.scope (LogDomain.POLO).info ("not trusting %s: %s", app.id, reason);
                return false;
            }
            return true;
        }

        private static bool is_listed (AutostartApp app, string program, string[] list) {
            var name = app.id.has_suffix (".desktop") ? app.id[0 : app.id.length - ".desktop".length] : app.id;
            return name in list || GLib.Path.get_basename (program) in list;
        }
    }
}
