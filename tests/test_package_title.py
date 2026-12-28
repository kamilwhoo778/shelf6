#!/usr/bin/env python3
"""Tests of tools/package_title.py (the release package), tools/check_client_id.py (the build secret check) and
tools/payload_catalog.py (the catalog that Payload Manager reads).

    python3 -I tests/test_package_title.py

The package is also fed through the service's own title update checks by tests/test_host.sh.
"""
import hashlib
import importlib.util
import json
import os
import stat
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import title_fixture  # noqa: E402

CHECKER = os.path.join(HERE, "..", "tools", "check_client_id.py")
CATALOG = os.path.join(HERE, "..", "tools", "payload_catalog.py")


def put(path, data):
    with open(path, "wb") as f:
        f.write(data)


def read(path):
    with open(path, "rb") as f:
        return f.read()


class PackageTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = title_fixture.make_dist(self.tmp.name, "02.000.000")
        self.out = os.path.join(self.tmp.name, "PPSA83626.zip")

    def pack(self, version="2.0.0"):
        return title_fixture.package(self.root, self.out, version, check=False)

    def test_package_holds_the_folder_and_nothing_else(self):
        r = self.pack()
        self.assertEqual(r.returncode, 0, r.stderr)
        with zipfile.ZipFile(self.out) as z:
            names = z.namelist()
            self.assertEqual(names[0], "PPSA83626/")
            self.assertTrue(all(n.startswith("PPSA83626/") for n in names))
            self.assertIn("PPSA83626/eboot.bin", names)
            self.assertIn("PPSA83626/assets/debrid-manager.elf", names)
            self.assertIn("PPSA83626/assets/dm/release-notes.txt", names)
            self.assertIn("PPSA83626/assets/", names)  # folders are entries too
            self.assertEqual(z.read("PPSA83626/assets/debrid-manager.elf"), title_fixture.ELF)
            self.assertEqual(z.read("PPSA83626/assets/pkg-installer.elf"), title_fixture.HELPER)
            modes = {i.filename: stat.S_IMODE(i.external_attr >> 16) for i in z.infolist()}
            self.assertEqual(modes["PPSA83626/eboot.bin"], 0o755)
            self.assertEqual(modes["PPSA83626/shaders/a.spv"], 0o644)
            self.assertEqual(modes["PPSA83626/assets/"], 0o755)

    def test_what_tells_who_built_it_is_refused(self):
        # a folder under a home folder has the builder's name in it, and so may the address of a copy of the project
        home = os.path.expanduser("~")
        for rel, text, why in (("eboot.bin", "\0/Users/someone/src/title/kit.cpp\0", "a path of the computer it was built on"),
                               ("licenses/GPL-3.0.txt", home + "/title", "a path of the computer it was built on"),
                               ("assets/NOTICES.txt", "https://github.com/Someone/debrid-manager-ps5", "another GitHub address of this project"),
                               ("assets/NOTICES.txt", "git@github.com:Someone/debrid-manager.git", "another GitHub address of this project"),
                               ("assets/NOTICES.txt", "github.com/johninnl-mirror/debrid-manager-ps5", "another GitHub address of this project")):
            path = os.path.join(self.root, rel)
            before = read(path)
            put(path, before + text.encode())
            r = self.pack()
            self.assertNotEqual(r.returncode, 0, rel)
            self.assertIn(f"{rel} holds {why}", r.stderr)
            self.assertNotIn("someone", r.stderr.lower())
            self.assertFalse(os.path.exists(self.out))
            put(path, before)
        put(os.path.join(self.root, "assets/NOTICES.txt"),
            b"https://github.com/drakmor/shadowMountPlus https://github.com/johninnl-mirror/debrid-manager "
            b"https://github.com/johninnl-mirror/debrid-manager/releases")
        r = self.pack()
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_executables_are_0755_and_the_rest_0644_whatever_the_build_left(self):
        # the build's eboot.bin and modules have no execute bit, and a script that has one is not an executable of the console
        for rel, mode in (("eboot.bin", 0o644), ("sce_module/libvk.prx", 0o644), ("sce_module/libc.PRX", 0o600),
                          ("assets/debrid-manager.elf", 0o644), ("assets/script.sh", 0o755), ("shaders/a.spv", 0o755)):
            os.chmod(os.path.join(self.root, rel), mode)
        self.assertEqual(self.pack().returncode, 0)
        with zipfile.ZipFile(self.out) as z:
            for info in z.infolist():
                mode = stat.S_IMODE(info.external_attr >> 16)
                name = info.filename.lower()
                base = name.rstrip("/").rsplit("/", 1)[-1]
                if info.is_dir():
                    want = 0o755
                elif base == "eboot.bin" or base.endswith((".prx", ".sprx", ".elf", ".self")):
                    want = 0o755
                else:
                    want = 0o644
                self.assertEqual(mode, want, info.filename)
            modes = {i.filename: stat.S_IMODE(i.external_attr >> 16) for i in z.infolist()}
            for name in ("eboot.bin", "sce_module/libvk.prx", "sce_module/libc.PRX", "sce_module/libm.sprx",
                         "tools/helper.self", "assets/debrid-manager.elf", "assets/pkg-installer.elf"):
                self.assertEqual(modes["PPSA83626/" + name], 0o755, name)
            self.assertEqual(modes["PPSA83626/assets/script.sh"], 0o644)
            self.assertEqual(modes["PPSA83626/sce_module/libfoo.prx.esbak"], 0o644)  # a backup of a module is not a module
            self.assertEqual(modes["PPSA83626/shaders/a.spv"], 0o644)

    def test_checksum_file_names_the_digest_of_the_zip(self):
        self.assertEqual(self.pack().returncode, 0)
        digest = hashlib.sha256(read(self.out)).hexdigest()
        self.assertEqual(read(self.out + ".sha256").decode(), f"{digest}  PPSA83626.zip\n")

    def test_mac_junk_is_left_out(self):
        put(os.path.join(self.root, ".DS_Store"), b"junk")
        put(os.path.join(self.root, "assets", ".DS_Store"), b"junk")
        self.assertEqual(self.pack().returncode, 0)
        with zipfile.ZipFile(self.out) as z:
            self.assertFalse([n for n in z.namelist() if n.endswith(".DS_Store")])

    def refused(self, why):
        r = self.pack()
        self.assertNotEqual(r.returncode, 0)
        self.assertIn(why, r.stderr)
        self.assertFalse(os.path.exists(self.out))
        self.assertFalse(os.path.exists(self.out + ".sha256"))

    def test_a_version_that_is_not_the_releases_is_refused(self):
        r = title_fixture.package(self.root, self.out, "2.0.1", check=False)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("the release is 2.0.1", r.stderr)
        self.assertFalse(os.path.exists(self.out))

    def test_a_missing_payload_is_refused(self):
        os.unlink(os.path.join(self.root, "assets", "debrid-manager.elf"))
        self.refused("assets/debrid-manager.elf is missing")

    def test_a_payload_that_is_not_an_elf_is_refused(self):
        put(os.path.join(self.root, "assets", "debrid-manager.elf"), b"not an elf")
        self.refused("not an ELF")

    def test_a_missing_or_damaged_installer_helper_is_refused(self):
        helper = os.path.join(self.root, "assets", "pkg-installer.elf")
        put(helper, b"not an elf")
        self.refused("assets/pkg-installer.elf is not an ELF")
        put(helper, b"")
        self.refused("assets/pkg-installer.elf is missing or empty")
        os.unlink(helper)
        self.refused("assets/pkg-installer.elf is missing")

    def test_missing_eboot_and_release_notes_are_refused(self):
        os.unlink(os.path.join(self.root, "eboot.bin"))
        self.refused("eboot.bin is missing")

    def test_the_home_screens_music_is_there_and_is_what_the_ps5_takes(self):
        music = os.path.join(self.root, "sce_sys", "snd0.at9")
        good = read(music)
        size = lambda n: good + b"JUNK" + struct.pack("<I", n - len(good) - 8) + bytes(n - len(good) - 8)
        put(music, size(2 << 20))
        self.assertEqual(self.pack().returncode, 0)  # the most the PS5 takes
        os.unlink(self.out), os.unlink(self.out + ".sha256")
        for data, why in ((size((2 << 20) + 2), "too large"), (good.replace(b"smpl", b"JUNK"), "no loop"), (b"OggS" + good[4:], "another format"),
                          (good.replace(struct.pack("<I", 48000), struct.pack("<I", 44100), 1), "another rate")):
            with self.subTest(why):
                put(music, data)
                self.refused("sce_sys/snd0.at9 is not what the PS5 takes")
        os.unlink(music)
        self.refused("sce_sys/snd0.at9 is missing")

    def test_the_app_has_its_music(self):
        with open(os.path.join(HERE, "..", "title/ps5/sce_sys/snd0.at9"), "rb") as f:
            put(os.path.join(self.root, "sce_sys", "snd0.at9"), f.read())
        self.assertEqual(self.pack().returncode, 0)

    def test_a_link_is_refused(self):
        os.symlink("/etc/passwd", os.path.join(self.root, "assets", "link"))
        self.refused("is a link")

    def test_what_a_release_must_not_carry_is_refused(self):
        put(os.path.join(self.root, ".env"), b"x")
        self.refused(".env must not be in a release")

    def test_another_title_is_refused(self):
        p = os.path.join(self.root, "sce_sys", "param.json")
        put(p, read(p).replace(b"PPSA83626", b"PPSA00000"))
        self.refused("not PPSA83626")


class LicenceTextsTest(unittest.TestCase):
    """title/ps5/tools/build-assets.py puts every shipped file's licence texts in one folder"""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.repo = os.path.join(HERE, "..")
        spec = importlib.util.spec_from_file_location("build_assets", os.path.join(self.repo, "title/ps5/tools/build-assets.py"))
        self.tool = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.tool)

    def test_the_service_and_the_helper_each_keep_their_own(self):
        with open(os.path.join(self.repo, "title/ps5/assets.json"), encoding="utf-8") as f:
            ours = [a for a in json.load(f)["assets"] if a["path"].endswith(".elf")]
        self.assertEqual([a["path"] for a in ours], ["debrid-manager.elf", "pkg-installer.elf"])
        for asset in ours:
            self.tool.copy_licences(asset, self.tool.Path(self.tmp.name))
        for name, source in (("LICENSE", "LICENSE"), ("NOTICE", "NOTICE"), ("pkg-installer-LICENSE.txt", "installer/LICENSE"),
                             ("pkg-installer-NOTICE.txt", "installer/NOTICE")):
            self.assertEqual(read(os.path.join(self.tmp.name, name)), read(os.path.join(self.repo, source)), name)
        notices = self.tool.notices_text(ours)
        self.assertIn("LICENSES/pkg-installer-LICENSE.txt, LICENSES/pkg-installer-NOTICE.txt", notices)

    def test_two_texts_of_one_name_stop_the_build(self):
        out = self.tool.Path(self.tmp.name)
        self.tool.copy_licences({"path": "a", "licence_file": "../../LICENSE"}, out)
        self.tool.copy_licences({"path": "b", "licence_file": "../../LICENSE"}, out)  # the same text twice is fine
        with self.assertRaises(SystemExit):
            self.tool.copy_licences({"path": "c", "licence_file": "../../installer/LICENSE"}, out)


class CheckClientIdTest(unittest.TestCase):
    VALUE = "unit-test-client-id"

    def run_check(self, *args, value=VALUE):
        env = {"PATH": os.environ.get("PATH", ""), "DM_CHECK_VALUE": value}
        return subprocess.run([sys.executable, "-I", CHECKER, "DM_CHECK_VALUE", *args], env=env, capture_output=True, text=True)

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)

    def write(self, name, data):
        path = os.path.join(self.tmp.name, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        put(path, data)
        return path

    def test_present_counts_and_never_prints_the_value(self):
        f = self.write("a.elf", b"\x7fELF" + self.VALUE.encode() + b"\0" + self.VALUE.encode())
        r = self.run_check("present", f)
        self.assertEqual((r.returncode, r.stdout.strip()), (0, "found 2"))
        self.assertNotIn(self.VALUE, r.stdout + r.stderr)
        self.assertEqual(self.run_check("present", self.write("b.elf", b"nothing")).returncode, 1)

    def test_absent_looks_in_folders_and_zip_members_and_allows_one_file(self):
        folder = os.path.join(self.tmp.name, "dist")
        self.write("dist/assets/debrid-manager.elf", self.VALUE.encode())
        self.write("dist/eboot.bin", b"clean")
        r = self.run_check("absent", folder)
        self.assertEqual(r.returncode, 1)
        self.assertIn("debrid-manager.elf", r.stdout)
        self.assertNotIn(self.VALUE, r.stdout + r.stderr)
        self.assertEqual(self.run_check("absent", folder, "--allow", "assets/debrid-manager.elf").returncode, 0)
        z = os.path.join(self.tmp.name, "t.zip")
        with zipfile.ZipFile(z, "w", zipfile.ZIP_DEFLATED) as zf:
            zf.writestr("PPSA83626/assets/debrid-manager.elf", self.VALUE * 10)
            zf.writestr("PPSA83626/eboot.bin", "clean")
        self.assertEqual(self.run_check("absent", z).returncode, 1)  # a compressed member is still looked into
        self.assertEqual(self.run_check("absent", z, "--allow", "PPSA83626/assets/debrid-manager.elf").returncode, 0)
        with zipfile.ZipFile(z, "a") as zf:
            zf.writestr("PPSA83626/assets/pkg-installer.elf", self.VALUE)  # the installer helper must not carry it
        self.assertEqual(self.run_check("absent", z, "--allow", "PPSA83626/assets/debrid-manager.elf").returncode, 1)

    def test_a_member_that_cannot_be_read_is_an_error_unless_skipped(self):
        z = os.path.join(self.tmp.name, "damaged.zip")
        with zipfile.ZipFile(z, "w", zipfile.ZIP_STORED) as zf:
            zf.writestr("a.bin", b"payload bytes")
        raw = bytearray(read(z))
        raw[raw.index(b"payload bytes")] ^= 0xFF  # the stored data no longer matches its CRC
        put(z, bytes(raw))
        self.assertEqual(self.run_check("absent", z).returncode, 2)
        self.assertEqual(self.run_check("absent", z, "--skip-unreadable").returncode, 0)

    def test_an_empty_value_is_an_error_not_a_pass(self):
        f = self.write("c.bin", b"anything")
        self.assertEqual(self.run_check("absent", f, value="").returncode, 2)


class CatalogTest(unittest.TestCase):
    def test_the_catalog_points_at_the_release_on_github(self):
        with tempfile.TemporaryDirectory() as tmp:
            elf = os.path.join(tmp, "debrid-manager.elf")
            put(elf, b"the service")
            r = subprocess.run([sys.executable, "-I", CATALOG, "v9.8.7", elf], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        entry = json.loads(r.stdout)["payloads"][0]
        self.assertEqual(entry["url"], "https://github.com/johninnl-mirror/debrid-manager/releases/download/v9.8.7/debrid-manager.elf")
        self.assertEqual(entry["source"], "https://github.com/johninnl-mirror/debrid-manager")
        self.assertEqual(entry["version"], "9.8.7")
        self.assertEqual(entry["checksum"], hashlib.sha256(b"the service").hexdigest())


if __name__ == "__main__":
    unittest.main(verbosity=1)
