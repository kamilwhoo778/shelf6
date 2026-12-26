#!/usr/bin/env python3
"""Checks that payloads start on the newest console firmware.

    payload_firmware.py FILE.elf...

The payload SDK's startup code (crt1.o) compares the console's firmware with every version it knows, and on any other it ends
the program before main(), with no message and no log line: the app then says that its service did not start. This looks for
those comparisons (cmp with the version, not the number alone, which can be in other data by chance).
Exits 0 when every file knows every version in NEEDED, 1 when one does not (and names what is missing), 2 on a wrong call.
"""
import re
import struct
import sys
from pathlib import Path

# The newest entry of the startup code: tools/sdk/ adds it to the SDK's. A new firmware goes there first, then here.
NEEDED = (0x1400, 0x1410, 0x1420, 0x1422, 0x1423, 0x1440, 0x1442)


def missing(data):
    """The versions of NEEDED that the file does not compare with: cmp eax (3d) or cmp r32 (81 /7) and the number."""
    return [fw for fw in NEEDED
            if not re.search(rb"(?:\x3d|\x81[\xf8-\xff])" + re.escape(struct.pack("<I", fw << 16)), data)]


def main(argv):
    if len(argv) < 2:
        print("usage: payload_firmware.py FILE.elf...", file=sys.stderr)
        return 2
    rc = 0
    for name in argv[1:]:
        data = Path(name).read_bytes()
        if data[:4] != b"\x7fELF":
            print(f"payload_firmware.py: {name} is not an ELF file", file=sys.stderr)
            return 2
        lost = missing(data)
        if lost:
            versions = ", ".join(f"{fw >> 8:x}.{fw & 0xff:02x}" for fw in lost)
            print(f"payload_firmware.py: {Path(name).name} does not start on firmware {versions}", file=sys.stderr)
            rc = 1
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv))
