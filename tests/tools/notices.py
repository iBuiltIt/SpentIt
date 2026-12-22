"""Offline notice contracts. No Qt installation, signing identity or network needed."""
import json
from pathlib import Path
import shutil
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import notice_inventory as inventory
from prepare_about import NOTICES, digest, encoded, resolve


class NoticeTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.stage = self.root / "stage"
        self.stage.mkdir()

    def test_profiles_and_installed_paths(self):
        for platform, qt, wanted, missing in (
            ("Windows", "6.8.3", ["3.5.2", "Mesa", "LLVM", "dxil.dll", "3.0.3", "10.45"],
             ["6.12.0", "Wayland", "ICU — 79.1"]),
            ("Linux", "6.8.3", ["3.0.13", "ICU — 73.2", "Qt Wayland", "3.0.3", "10.45"],
             ["6.12.0", "dxil.dll", "ICU — 79.1"]),
            ("Darwin", "6.12.0", ["3.5.9", "4.1.0", "ICU — 79.1", "3.2.1", "libpng — 1.6.59"],
             ["GLib —", "gettext libintl —", "MD4C — 0.6.0", "Qt Wayland"])
        ):
            with self.subTest(platform=platform):
                result = resolve(NOTICES, platform, qt, "1.2.3", package=True)
                text = result.about.decode("utf-8")
                for s in wanted + ["PCRE2 — 10.49", "SQLCipher Community", "tree/v1.2.3"]:
                    self.assertIn(s, text, s)
                for s in missing + ["Notice coverage", "@QT_VERSION@"]:
                    self.assertNotIn(s, text, s)
                manifest = json.loads(result.files["manifest.json"])
                self.assertEqual(manifest["version"], "1.2.3")
                rows = json.loads(result.about)
                self.assertEqual(len(rows), len(manifest["components"]) + 1)
                for row, entry in zip(rows, manifest["components"]):
                    self.assertEqual(row["label"], entry["name"] + " — " + entry["version"])
                    for path in entry["files"]:
                        self.assertNotIn("..", Path(path).parts)
                        data = result.files[path]
                        self.assertEqual(manifest["sha256"][path], digest(data))
                        self.assertIn(data.decode("utf-8"), row["text"])
                self.assertEqual(result.files["rebuilding.txt"].decode("utf-8"), rows[-1]["text"])
                lock = json.loads((NOTICES / f"{platform}.json").read_bytes())
                self.assertEqual(lock["profile"], inventory.review(self.stage, platform)["profile"])
                self.assertEqual(lock["qt"], qt)

    def test_shared_text(self):
        result = resolve(NOTICES, "Darwin", "6.12.0", "1.2.3", package=True)
        self.assertEqual([k for k in result.files if "openssl" in k], ["notices/openssl-3.txt"])

    def test_unknown_and_development(self):
        for platform, qt in [("Linux", "6.12.0"), ("Windows", "6.8.4"), ("Unknown", "6.8.3")]:
            with self.assertRaisesRegex(ValueError, "No reviewed"):
                resolve(NOTICES, platform, qt, "1.2.3", package=True)
        rows = json.loads(resolve(NOTICES, "Darwin", "6.13.0", "1.2.3", package=False).about)
        self.assertEqual(rows[0]["label"], "Notice coverage")
        self.assertFalse(any("6.12.0" in row["label"] for row in rows))

    @unittest.skipIf(sys.platform == "win32", "Homebrew fixture uses directory symlinks")
    def test_homebrew_is_separate(self):
        prefix = self.root / "Cellar"
        qt = prefix / "qtbase/6.12.0"
        qt.mkdir(parents=True)
        (self.root / "opt").mkdir()
        (prefix / "libpng/1.6.59").mkdir(parents=True)
        (self.root / "opt/libpng").symlink_to(prefix / "libpng/1.6.59", target_is_directory=True)
        result = resolve(NOTICES, "Darwin", "6.12.0", "1.2.3", package=False, qt_dir=qt)
        self.assertIn("libpng — 1.6.59", result.about.decode("utf-8"))
        self.assertNotIn("notices/icu4c-79.txt", result.files)

    def test_modified_or_missing_text(self):
        notices = self.copy_catalog()
        path = notices / "qtwayland-6.8.3.txt"
        path.write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, "digest"):
            resolve(notices, "Linux", "6.8.3", "1.2.3", package=True)
        path.unlink()
        with self.assertRaises(FileNotFoundError):
            resolve(notices, "Linux", "6.8.3", "1.2.3", package=True)

    def copy_catalog(self):
        notices = self.root / "third_party/notices"
        shutil.copytree(NOTICES, notices)
        for path in ["LICENSE", "third_party/sqlcipher/LICENSE.md", "third_party/pcre2/LICENSE.md"]:
            (self.root / path).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(NOTICES.parents[1] / path, self.root / path)
        return notices

    def test_stage_and_stale_executable(self):
        notices = self.copy_catalog()
        result = resolve(notices, "Windows", "6.8.3", "1.2.3", package=True)
        exe = self.stage / "iSpentIt.exe"
        exe.write_bytes(b"MZ" + result.about)
        lock = inventory.review(self.stage, "Windows", notices)
        (notices / "Windows.json").write_bytes(encoded(lock))
        inventory.install(self.stage, "Windows", "1.2.3", notices)
        folder = self.stage / "Licenses"
        inventory.verify(self.stage, "Windows", "1.2.3", notices)
        stale = folder / "unreviewed.txt"
        stale.write_bytes(b"obsolete")
        with self.assertRaisesRegex(ValueError, "unreviewed.txt"):
            inventory.verify_files(folder, result.files)
        stale.unlink()
        (folder / "manifest.json").unlink()
        with self.assertRaisesRegex(ValueError, "manifest.json"):
            inventory.verify_files(folder, result.files)
        exe.write_bytes(b"MZstale")
        with self.assertRaisesRegex(ValueError, "executable"):
            inventory.install(self.stage, "Windows", "1.2.3", notices)

    def test_macos_signatures_and_payload_changes(self):
        data = bytearray(512)
        data[:8] = bytes.fromhex("cffaedfe0c000001")
        struct.pack_into("<I", data, 16, 2)
        struct.pack_into("<II16s", data, 32, 0x19, 152, b"__TEXT")
        struct.pack_into("<I", data, 32 + 64, 1)
        struct.pack_into("<I", data, 32 + 72 + 48, 256)
        struct.pack_into("<II16s", data, 184, 0x19, 72, b"__LINKEDIT")
        struct.pack_into("<Q", data, 184 + 40, 448)
        library = self.stage / "plugin.dylib"
        library.write_bytes(data)
        before = inventory.inventory(self.stage, "Darwin")
        data[-1] = 1
        library.write_bytes(data)
        (self.stage / "CodeResources").write_bytes(b"ticket")
        self.assertEqual(before, inventory.inventory(self.stage, "Darwin"))
        data[256] = 1
        library.write_bytes(data)
        self.assertNotEqual(before, inventory.inventory(self.stage, "Darwin"))
        with self.assertRaises(ValueError):
            inventory.macho_payload(data[:64])

    def test_changed_dependency_or_assets(self):
        plugin = self.stage / "plugin.dll"
        plugin.write_bytes(b"MZ first")
        expected = inventory.review(self.stage, "Windows")
        for payload in (b"MZ updated", None):
            if payload:
                plugin.write_bytes(payload)
            else:
                plugin.unlink()
            with self.assertRaisesRegex(ValueError, "plugin.dll"):
                inventory.check_inventory(inventory.review(self.stage, "Windows"), expected)
        plugin.write_bytes(b"MZ first")
        for name in ["extra.dll", "New.qml"]:
            path = self.stage / name
            path.write_bytes(b"new")
            with self.assertRaisesRegex(ValueError, "Unreviewed"):
                inventory.check_inventory(inventory.review(self.stage, "Windows"), expected)
            path.unlink()


if __name__ == "__main__":
    unittest.main()
