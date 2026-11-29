/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

namespace Polo.Protocols {
    public class AppMenus : GLib.Object {
        private Backend.Server server;
        private Policy.Model model;
        private Window? watched = null;
        private Backend.Toplevel? toplevel = null;
        private uint pending_clear = 0;

        public AppMenus (Backend.Server server, Policy.Model model) {
            this.server = server;
            this.model = model;
            model.focus_changed.connect (follow);
            follow ();
        }

        public void shutdown () {
            model.focus_changed.disconnect (follow);
            cancel_clear ();
            watch (null);
            server.clear_active_appmenu ();
        }

        private void follow () {
            var window = model.focused;
            if (window != null && window.window_type == Marco.WindowType.DESKTOP) {
                window = null;
            }
            if (window != watched) {
                watch (window);
            }
            send ();
        }

        private void watch (Window? window) {
            if (watched != null) {
                watched.notify["title"].disconnect (on_window_changed);
                watched.notify["app-id"].disconnect (on_window_changed);
            }
            if (toplevel != null) {
                toplevel.appmenu_changed.disconnect (send);
            }
            watched = window;
            var adapter = window != null ? window.adapter as Shell.XdgWindow : null;
            toplevel = adapter != null ? adapter.toplevel : null;
            if (watched != null) {
                watched.notify["title"].connect (on_window_changed);
                watched.notify["app-id"].connect (on_window_changed);
            }
            if (toplevel != null) {
                toplevel.appmenu_changed.connect (send);
            }
        }

        private void on_window_changed (GLib.Object object, GLib.ParamSpec pspec) {
            send ();
        }

        private void cancel_clear () {
            if (pending_clear != 0) {
                GLib.Source.remove (pending_clear);
                pending_clear = 0;
            }
        }

        private bool clear_when_idle () {
            pending_clear = 0;
            if (watched == null) {
                server.clear_active_appmenu ();
            }
            return GLib.Source.REMOVE;
        }

        private void send () {
            if (watched == null) {
                if (pending_clear == 0) {
                    pending_clear = GLib.Idle.add (clear_when_idle);
                }
                return;
            }
            cancel_clear ();
            server.set_active_appmenu (watched.app_id, watched.title,
                                       toplevel != null ? (uint) toplevel.get_pid () : 0,
                                       toplevel != null ? toplevel.get_appmenu_service_name () : null,
                                       toplevel != null ? toplevel.get_appmenu_object_path () : null);
        }
    }
}
