#!/usr/bin/env python3
# Copyright 2026 Kerem Soke
# SPDX-License-Identifier: GPL-3.0-or-later
"""po/POTFILES.in lists every source file with strings marked for Polo's domain and nothing
that is gone, sorted as MATE keeps it. With a translation in POLO_LOCALE_DIR, polo --help comes
out translated (glibc ignores LANGUAGE under C and C.UTF-8, so it needs another UTF-8 locale).

  test-i18n.py SOURCE_ROOT POLO
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile

MARKED = re.compile(r'(?<![A-Za-z0-9_])N?_\s*\(\s*"')
SOURCE_DIRS = ("src", "shell-ui")
GERMAN = {
    "Print version information and exit": "Versionsinformationen ausgeben und beenden",
    "- the MATE Wayland compositor and session": "- der MATE-Wayland-Compositor und die Sitzung",
}


def check(condition, message):
    if not condition:
        print("check failed: " + message, file=sys.stderr)
        sys.exit(1)


def potfiles(root):
    with open(os.path.join(root, "po", "POTFILES.in")) as f:
        entries = [line.strip() for line in f if line.strip() and not line.startswith("#")]
    check(entries == sorted(entries), "po/POTFILES.in is not sorted")
    for entry in entries:
        check(os.path.exists(os.path.join(root, entry)), f"po/POTFILES.in lists {entry}, which is gone")
    marked = set()
    for top in SOURCE_DIRS:
        for directory, _, names in os.walk(os.path.join(root, top)):
            for name in names:
                if not name.endswith((".vala", ".c")):
                    continue
                path = os.path.join(directory, name)
                with open(path, encoding="utf-8") as f:
                    if MARKED.search(f.read()):
                        marked.add(os.path.relpath(path, root))
    missing = sorted(marked - set(entries))
    check(not missing, "po/POTFILES.in misses " + ", ".join(missing))


def utf8_locale():
    try:
        names = subprocess.run(["locale", "-a"], capture_output=True, text=True).stdout.split()
    except FileNotFoundError:
        return None
    for name in names:
        lower = name.lower()
        if lower.replace("-", "").endswith(".utf8") and not lower.startswith(("c.", "posix")):
            return name
    return None


def translated_help(polo):
    msgfmt = shutil.which("msgfmt")
    locale = utf8_locale()
    if not msgfmt or not locale:
        return
    tmp = tempfile.mkdtemp(prefix="polo-i18n-")
    try:
        po = os.path.join(tmp, "de.po")
        with open(po, "w", encoding="utf-8") as f:
            f.write('msgid ""\nmsgstr ""\n"Content-Type: text/plain; charset=UTF-8\\n"\n\n')
            for msgid, msgstr in GERMAN.items():
                f.write(f'msgid "{msgid}"\nmsgstr "{msgstr}"\n\n')
        os.makedirs(os.path.join(tmp, "de", "LC_MESSAGES"))
        subprocess.run([msgfmt, "-o", os.path.join(tmp, "de", "LC_MESSAGES", "polo.mo"), po], check=True)
        env = dict(os.environ, LC_ALL=locale, LANGUAGE="de")
        env.pop("LANG", None)
        english = subprocess.run([polo, "--help"], env=dict(env, POLO_LOCALE_DIR=os.path.join(tmp, "none")),
                                 capture_output=True, text=True, timeout=30).stdout
        check("Print version information and exit" in english, "polo --help has no English text: " + english)
        german = subprocess.run([polo, "--help"], env=dict(env, POLO_LOCALE_DIR=tmp),
                                capture_output=True, text=True, timeout=30).stdout
        for msgstr in GERMAN.values():
            check(msgstr in german, f"polo --help is not translated ({msgstr!r} missing): {german}")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def main():
    root, polo = sys.argv[1], sys.argv[2]
    potfiles(root)
    translated_help(polo)
    print("ok")


main()
