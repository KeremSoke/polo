/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The popups never take the keyboard, so a screen reader has no focus to
 * follow there: what they show is announced (ATK's notification, AT-SPI's
 * object:announcement, which Orca speaks).
 */

namespace PoloShellUi {
    namespace A11y {
        private const uint OSD_VOLUME = 1;
        private const uint OSD_BRIGHTNESS = 2;
        private const int LIVE_POLITE = 1;

        public void announce (Gtk.Widget widget, string? text) {
            if (text == null || text.strip () == "") {
                return;
            }
            var accessible = widget.get_accessible ();
            if (accessible != null) {
                GLib.Signal.emit_by_name (accessible, "notification", text.strip (), LIVE_POLITE);
            }
        }

        private static string? message_for (string icon) {
            switch (icon) {
                case "input-touchpad":
                    return _("Touchpad on");
                case "touchpad-disabled":
                    return _("Touchpad off");
                case "media-eject":
                    return _("Eject");
                case "airplane-mode-symbolic":
                    return _("Airplane mode");
                case "bluetooth-disabled-symbolic":
                    return _("Bluetooth off");
                case "bluetooth-active-symbolic":
                    return _("Bluetooth on");
                case "video-joined-displays-symbolic":
                    return _("Mirrored screens");
                case "video-single-display-symbolic":
                    return _("One screen");
                default:
                    return null;
            }
        }

        public string? osd_words (uint kind, string? icon, string? text, int value) {
            if (text != null && text.strip () != "") {
                return value >= 0 ? "%s %d%%".printf (text.strip (), value) : text.strip ();
            }
            string first = icon != null ? icon.split (",")[0] : "";
            if (kind == OSD_VOLUME) {
                bool microphone = first.has_prefix ("microphone");
                if (first.has_suffix ("muted")) {
                    return microphone ? _("Microphone muted") : _("Volume muted");
                }
                return (microphone ? _("Microphone %d%%") : _("Volume %d%%")).printf (value);
            }
            if (kind == OSD_BRIGHTNESS) {
                bool keyboard = first.contains ("kbd");
                if (value < 0) {
                    return keyboard ? _("Keyboard brightness") : _("Brightness");
                }
                return (keyboard ? _("Keyboard brightness %d%%") : _("Brightness %d%%")).printf (value);
            }
            return message_for (first);
        }
    }
}
