#!/usr/bin/env python3
"""tools/payload_firmware.py: does a payload's startup code know the firmware this app is made for?

    python3 -I tests/test_payload_firmware.py
"""
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TOOL = ROOT / "tools" / "payload_firmware.py"
FW14 = (0x1400, 0x1410, 0x1420, 0x1422, 0x1423, 0x1440, 0x1442)


def cmp_eax(fw):
    return b"\x3d" + struct.pack("<I", fw << 16)


def cmp_reg(fw, reg=0xFE, rex=b"\x41"):
    return rex + b"\x81" + bytes([reg]) + struct.pack("<I", fw << 16)


class PayloadFirmware(unittest.TestCase):
    def run_on(self, *contents):
        with tempfile.TemporaryDirectory() as folder:
            files = []
            for i, data in enumerate(contents):
                files.append(Path(folder) / f"payload{i}.elf")
                files[-1].write_bytes(data)
            r = subprocess.run([sys.executable, "-I", str(TOOL), *map(str, files)], capture_output=True, text=True)
            return r.returncode, r.stdout + r.stderr

    def test_knows_every_one(self):
        code = b"\x7fELF" + b"\x90".join(cmp_reg(fw) for fw in (0x1360, *FW14))
        self.assertEqual(self.run_on(code)[0], 0)
        self.assertEqual(self.run_on(b"\x7fELF" + b"".join(cmp_eax(fw) for fw in FW14))[0], 0)

    def test_startup_code_that_ends_at_13_60(self):
        rc, out = self.run_on(b"\x7fELF" + cmp_reg(0x1342) + cmp_reg(0x1360))
        self.assertEqual(rc, 1)
        for name in ("14.00", "14.23", "14.40", "14.42"):
            self.assertIn(name, out)

    def test_one_missing_is_named(self):
        rc, out = self.run_on(b"\x7fELF" + b"".join(cmp_reg(fw) for fw in FW14 if fw != 0x1440))
        self.assertEqual(rc, 1)
        self.assertIn("14.40", out)
        self.assertNotIn("14.42", out)

    def test_the_number_alone_does_not_count(self):
        data = b"\x7fELF" + b"".join(b"\x00" + struct.pack("<I", fw << 16) for fw in FW14)
        self.assertEqual(self.run_on(data)[0], 1)

    def test_every_file_is_checked(self):
        good = b"\x7fELF" + b"".join(cmp_reg(fw) for fw in FW14)
        rc, out = self.run_on(good, b"\x7fELF" + cmp_reg(0x1360))
        self.assertEqual(rc, 1)
        self.assertIn("payload1.elf", out)
        self.assertNotIn("payload0.elf", out)

    def test_nothing_to_check_is_an_error(self):
        self.assertEqual(self.run_on()[0], 2)
        self.assertEqual(self.run_on(b"no ELF")[0], 2)

    def test_the_patch_names_the_same_firmware(self):
        """What the startup code is patched for (tools/sdk/) and what is checked cannot drift apart."""
        patch = "".join(p.read_text() for p in sorted((ROOT / "tools" / "sdk").glob("*.patch")))
        for fw in FW14:
            self.assertIn(f"+  case 0x{fw:04x}0000:", patch)


if __name__ == "__main__":
    unittest.main()
