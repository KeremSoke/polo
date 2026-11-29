/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What makes a client that Polo did not start trustworthy: its executable is
 * on a list and is a root-owned file nobody else can write.
 */

namespace Polo.Policy.TrustRules {
    private const uint32 GROUP_OR_OTHER_WRITABLE = 0x12;

    public static bool root_owned_file (string? path) {
        if (path == null || !GLib.Path.is_absolute (path)) {
            return false;
        }
        try {
            var info = GLib.File.new_for_path (path).query_info (
                "standard::type,unix::uid,unix::mode", GLib.FileQueryInfoFlags.NONE);
            return info.get_file_type () == GLib.FileType.REGULAR &&
                   info.get_attribute_uint32 ("unix::uid") == 0 &&
                   (info.get_attribute_uint32 ("unix::mode") & GROUP_OR_OTHER_WRITABLE) == 0;
        } catch (GLib.Error e) {
            return false;
        }
    }

    public static bool system_file (string? path) {
        if (!root_owned_file (path)) {
            return false;
        }
        var home = GLib.Environment.get_home_dir ();
        if (path.has_prefix (home + "/")) {
            return false;
        }
        try {
            var info = GLib.File.new_for_path (GLib.Path.get_dirname (path)).query_info (
                "standard::type,unix::uid,unix::mode", GLib.FileQueryInfoFlags.NONE);
            return info.get_file_type () == GLib.FileType.DIRECTORY &&
                   info.get_attribute_uint32 ("unix::uid") == 0 &&
                   (info.get_attribute_uint32 ("unix::mode") & GROUP_OR_OTHER_WRITABLE) == 0;
        } catch (GLib.Error e) {
            return false;
        }
    }

    public static bool executable_trusted (string? path, string[] allowed) {
        return path != null && path in allowed && root_owned_file (path);
    }

    public static int program_index (string[] argv) {
        int i = 0;
        if (argv.length > 0 && GLib.Path.get_basename (argv[0]) == "env") {
            i = 1;
            while (i < argv.length && (argv[i].contains ("=") || argv[i].has_prefix ("-"))) {
                i++;
            }
        }
        return i;
    }

    public static string? root_owned_program (string program) {
        var path = GLib.Path.is_absolute (program) ? program : GLib.Environment.find_program_in_path (program);
        return path != null && root_owned_file (path) ? path : null;
    }

    public static string[]? pinned_argv (string[] argv, bool from_system_file) {
        int index = program_index (argv);
        if (index >= argv.length || (index > 0 && !from_system_file)) {
            return null;
        }
        var pinned = new string[argv.length];
        for (int i = 0; i < argv.length; i++) {
            pinned[i] = argv[i];
        }
        int[] programs = index > 0 ? new int[] { 0, index } : new int[] { 0 };
        foreach (int i in programs) {
            var path = root_owned_program (argv[i]);
            if (path == null) {
                return null;
            }
            pinned[i] = path;
        }
        return pinned;
    }
}
