#!/usr/bin/env python3
"""Checks, by count only, whether a build secret is in files. The value is never printed.

    check_client_id.py VAR present FILE
    check_client_id.py VAR absent PATH... [--allow NAME]... [--skip-unreadable]

VAR names an environment variable that holds the value (so it is not on a command line or in a log).
present: exits 0 when FILE contains the value, 1 when it does not (and says "found N" or "not found").
absent:  exits 0 when none of the files contain it. A PATH is a file, a folder (every file below it) or a .zip
         (every member, uncompressed). --allow NAME lets the file or member whose path ends in NAME carry it.
         Names of offending files are listed, never the value. A zip member that cannot be read (encrypted, damaged)
         is an error (exit 2), because it could hide the value; --skip-unreadable only notes it.
"""
import os
import sys
import zipfile
import zlib


def count(data, needle):
    return data.count(needle)


def files_below(path):
    if os.path.isdir(path):
        for root, _dirs, names in os.walk(path):
            for name in sorted(names):
                yield os.path.join(root, name)
    else:
        yield path


def scan(path, needle, allow, unreadable):
    """Yields (name, occurrences) for what carries the value and is not allowed to; unreadable members are collected."""
    for file in files_below(path):
        if os.path.islink(file):
            continue
        raw = True
        if file.endswith(".zip") and zipfile.is_zipfile(file):
            before = len(unreadable)
            with zipfile.ZipFile(file) as z:
                for info in z.infolist():
                    if info.is_dir():
                        continue
                    try:
                        found = count(z.read(info), needle)
                    except (RuntimeError, NotImplementedError, zipfile.BadZipFile, zlib.error, OSError):
                        unreadable.append(f"{file}!{info.filename}")
                        continue
                    if found and not any(info.filename.endswith(a) for a in allow):
                        yield f"{file}!{info.filename}", found
            # every member was read: its bytes are covered above (and an allowed member must not flag the zip itself);
            # otherwise the zip's own bytes are looked at too, where a stored member would show
            raw = len(unreadable) > before
        if raw:
            with open(file, "rb") as f:
                found = count(f.read(), needle)
            if found and not any(file.endswith(a) for a in allow):
                yield file, found


def main(argv):
    if len(argv) < 4 or argv[2] not in ("present", "absent"):
        print(__doc__.strip().splitlines()[0], file=sys.stderr)
        return 2
    value = os.environ.get(argv[1], "")
    if not value:
        print(f"check_client_id.py: {argv[1]} is empty", file=sys.stderr)
        return 2
    needle = value.encode()
    if argv[2] == "present":
        with open(argv[3], "rb") as f:
            found = count(f.read(), needle)
        print(f"found {found}" if found else "not found")
        return 0 if found else 1
    allow, paths, args, skip = [], [], argv[3:], False
    while args:
        arg = args.pop(0)
        if arg == "--allow":
            allow.append(args.pop(0))
        elif arg == "--skip-unreadable":
            skip = True
        else:
            paths.append(arg)
    bad, unreadable = [], []
    for path in paths:
        bad.extend(scan(path, needle, allow, unreadable))
    if bad:
        for name, found in bad:
            print(f"found {found} in {name}")
        return 1
    if unreadable:
        print(f"{len(unreadable)} zip member(s) could not be read" + ("" if skip else ": " + ", ".join(unreadable[:5])))
        if not skip:
            return 2
    print(f"not found in {len(paths)} path(s)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
