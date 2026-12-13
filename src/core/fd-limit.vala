/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * meta_context_raise_rlimit_nofile (): Polo holds an fd for every shm and
 * dmabuf buffer of its clients and of its own frames, so it raises its soft
 * open-file limit to the hard limit. Programs it starts get the original
 * limit back, since some still use select ().
 */

namespace Polo {
    public class FdLimit : GLib.Object {
        [CCode (cname = "struct rlimit", cheader_filename = "sys/resource.h", has_type_id = false)]
        private extern struct Limit {
            [CCode (cname = "rlim_cur")]
            uint64 soft;
            [CCode (cname = "rlim_max")]
            uint64 hard;
        }

        [CCode (cname = "RLIMIT_NOFILE", cheader_filename = "sys/resource.h")]
        private extern const int RLIMIT_NOFILE;

        [CCode (cname = "getrlimit", cheader_filename = "sys/resource.h")]
        private static extern int getrlimit (int resource, out Limit limit);

        [CCode (cname = "setrlimit", cheader_filename = "sys/resource.h")]
        private static extern int setrlimit (int resource, Limit limit);

        private static Limit saved;
        private static bool raised = false;

        public static void raise () {
            if (raised) {
                return;
            }
            Limit limit;
            if (getrlimit (RLIMIT_NOFILE, out limit) != 0) {
                return;
            }
            saved = limit;
            limit.soft = limit.hard;
            if (setrlimit (RLIMIT_NOFILE, limit) != 0) {
                Logging.scope (LogDomain.POLO).info ("cannot raise the open-file limit: %s",
                                                     GLib.strerror (GLib.errno));
                return;
            }
            raised = true;
            Logging.scope (LogDomain.POLO).info ("open-file limit %llu (was %llu)", limit.soft, saved.soft);
        }

        /* A GLib.SpawnChildSetupFunc: runs in the child between fork and exec. */
        public static void restore_in_child () {
            if (raised) {
                setrlimit (RLIMIT_NOFILE, saved);
            }
        }
    }
}
