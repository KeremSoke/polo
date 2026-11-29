/*
 * Copyright 2026 Kerem Soke
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Which programs Polo vouches for without having started them: a listed path
 * that is a root-owned file nobody else can write.
 */

using Polo.Policy;

void test_root_owned_file () {
    assert (TrustRules.root_owned_file ("/usr/bin/true"));
    assert (!TrustRules.root_owned_file (null));
    assert (!TrustRules.root_owned_file ("usr/bin/true"));
    assert (!TrustRules.root_owned_file ("/usr/bin"));
    assert (!TrustRules.root_owned_file ("/usr/bin/this-does-not-exist"));
    assert (!TrustRules.root_owned_file ("/usr/bin/true (deleted)"));
}

void test_user_owned_file_is_refused () {
    string path;
    try {
        int fd = GLib.FileUtils.open_tmp ("polo-trust-XXXXXX", out path);
        Posix.close (fd);
    } catch (GLib.FileError e) {
        error ("%s", e.message);
    }
    if (Posix.getuid () != 0) {
        assert (!TrustRules.root_owned_file (path));
        assert (!TrustRules.executable_trusted (path, { path }));
    }
    GLib.FileUtils.chmod (path, 0666);
    assert (!TrustRules.root_owned_file (path));
    assert (!TrustRules.executable_trusted (path, { path }));
    GLib.FileUtils.unlink (path);
}

void test_list_decides () {
    assert (TrustRules.executable_trusted ("/usr/bin/true", { "/usr/bin/true" }));
    assert (TrustRules.executable_trusted ("/usr/bin/true", { "/usr/bin/false", "/usr/bin/true" }));
    assert (!TrustRules.executable_trusted ("/usr/bin/true", { "/usr/bin/false" }));
    assert (!TrustRules.executable_trusted ("/usr/bin/true", {}));
    assert (!TrustRules.executable_trusted (null, { "/usr/bin/true" }));
}

void test_pinned_argv () {
    var plain = TrustRules.pinned_argv ({ "true", "--flag" }, false);
    assert (plain != null && plain[0].has_suffix ("/true") && GLib.Path.is_absolute (plain[0]));
    assert (plain[1] == "--flag");

    assert (TrustRules.pinned_argv ({ "env", "LD_PRELOAD=/tmp/x.so", "true" }, false) == null);
    var wrapped = TrustRules.pinned_argv ({ "env", "FOO=1", "true" }, true);
    assert (wrapped != null && wrapped[0].has_suffix ("/env") && wrapped[1] == "FOO=1");
    assert (wrapped[2].has_suffix ("/true") && GLib.Path.is_absolute (wrapped[2]));

    assert (TrustRules.pinned_argv ({ "env", "FOO=1" }, true) == null);
    assert (TrustRules.pinned_argv ({}, true) == null);
    assert (TrustRules.pinned_argv ({ "/usr/bin/this-does-not-exist" }, true) == null);

    string path;
    try {
        int fd = GLib.FileUtils.open_tmp ("polo-trust-XXXXXX", out path);
        Posix.close (fd);
    } catch (GLib.FileError e) {
        error ("%s", e.message);
    }
    GLib.FileUtils.chmod (path, 0755);
    if (Posix.getuid () != 0) {
        assert (TrustRules.pinned_argv ({ path }, true) == null);
        assert (!TrustRules.system_file (path));
    }
    GLib.FileUtils.unlink (path);
}

void test_system_file () {
    assert (TrustRules.system_file ("/usr/bin/true"));
    assert (!TrustRules.system_file (null));
    assert (!TrustRules.system_file ("/usr/bin/this-does-not-exist"));
}

int main (string[] args) {
    GLib.Test.init (ref args);
    GLib.Test.add_func ("/trust-rules/root-owned-file", test_root_owned_file);
    GLib.Test.add_func ("/trust-rules/user-owned-file", test_user_owned_file_is_refused);
    GLib.Test.add_func ("/trust-rules/list", test_list_decides);
    GLib.Test.add_func ("/trust-rules/pinned-argv", test_pinned_argv);
    GLib.Test.add_func ("/trust-rules/system-file", test_system_file);
    return GLib.Test.run ();
}
