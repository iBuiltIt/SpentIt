"""Check Windows packaging decisions without an SDK or a signing identity."""
from contextlib import redirect_stderr
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import zipfile
from unittest.mock import patch
import xml.etree.ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import package


class WindowsPackagingTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="iSpentIt packaging ")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def test_about_notices_use_explicit_utf8(self):
        notices = package.REPO / "third_party" / "notices"
        output = self.root / "about" / "components.json"
        # Reject implicit locale encoding even on machines whose default is UTF-8.
        command = [sys.executable, "-X", "warn_default_encoding", "-W", "error::EncodingWarning",
                   str(package.REPO / "tools" / "prepare_about.py"), "--notices", str(notices),
                   "--output", str(output), "--platform", "Windows", "--qt-version", "6.8.3",
                   "--qt-cmake-dir", str(self.root), "--app-version", "1.2.3", "--package"]
        subprocess.run(command, check=True)
        rows = json.loads(output.read_text(encoding="utf-8"))
        catalog = (notices / "qtbase-6.8.3.txt").read_text(encoding="utf-8")
        self.assertTrue(any(catalog in row["text"] for row in rows))
        # A second CMake configure also has to read the existing JSON.
        subprocess.run(command, check=True)
        self.assertEqual(json.loads(output.read_text(encoding="utf-8")), rows)

    def test_embedded_windows_manifest(self):
        exe = self.root / "iSpentIt.exe"
        source = package.REPO / "packaging" / "windows" / "iSpentIt.manifest"
        assembly = ET.parse(source).getroot()
        self.assertEqual(assembly.tag, "{urn:schemas-microsoft-com:asm.v1}assembly")
        # Simulate the linker's merge with the default execution-level manifest.
        trust = ET.fromstring(
            '<trustInfo xmlns="urn:schemas-microsoft-com:asm.v3"><security><requestedPrivileges>'
            '<requestedExecutionLevel level="asInvoker" uiAccess="false"/>'
            '</requestedPrivileges></security></trustInfo>')
        assembly.append(trust)
        merged = ET.tostring(assembly, encoding="unicode")

        def extract(cmd, env):
            self.assertEqual(cmd[:3], ["mt.exe", "-nologo", f"-inputresource:{exe};#1"])
            Path(cmd[3].removeprefix("-out:")).write_text(xml, encoding="utf-8")

        with patch.object(package, "run", extract):
            xml = merged
            package.check_windows_manifest(exe, {})
            for old, new in (("PerMonitorV2", "PerMonitor"), ("dpiAwareness", "unknown"),
                             ("asInvoker", "requireAdministrator"), ("false", "true"),
                             ("requestedExecutionLevel", "unknown")):
                with self.subTest(change=old), self.assertRaises(SystemExit):
                    xml = merged.replace(old, new)
                    package.check_windows_manifest(exe, {})

    def test_manifest(self):
        root = ET.fromstring(package.msix_manifest("1.23.456"))
        self.assertEqual(root.find("{*}Identity").attrib, {
            "Version": "1.23.456.0", "ProcessorArchitecture": "x64",
            "Name": "iBuiltIt.iSpentIt", "Publisher": "CN=024B7380-73B1-45D0-92ED-BFD725B6A8EA",
        })
        self.assertEqual(root.findtext(".//{*}PublisherDisplayName"), "iBuiltIt")
        self.assertEqual(root.findtext(".//{*}DisplayName"), "iSpentIt")
        app = root.find(".//{*}Application")
        self.assertEqual(app.get("Executable"), "iSpentIt.exe")
        self.assertEqual(app.get("EntryPoint"), "Windows.FullTrustApplication")
        self.assertEqual([c.get("Name") for c in root.find("{*}Capabilities")], ["runFullTrust"])
        association = app.find(".//{*}FileTypeAssociation")
        self.assertEqual(association.get("Parameters"), '"%1"')
        self.assertCountEqual([ft.text for ft in association.findall(".//{*}FileType")], [".ispentit", ".spentit"])

    def test_version_bounds(self):
        package.msix_manifest("65535.0.65535")
        for version in ("0.1.2", "1.2", "1.2.3.4", "01.0.0", "1.0.65536", "1.0.1-beta"):
            with self.subTest(version=version), self.assertRaises(SystemExit):
                package.msix_manifest(version)

    def test_isolation_and_incompatible_flags(self):
        with patch.object(package.platform, "system", return_value="Windows"), redirect_stderr(io.StringIO()):
            normal = package.parse_args([])
            store = package.parse_args(["--ms-store"])
            self.assertFalse(normal.ms_store)
            self.assertEqual(store.dist, normal.dist / "ms-store")
            self.assertEqual(store.build_dir, normal.build_dir / "ms-store")
            for flags in (["--skip-build"], ["--sign"], ["--identity", "someone"]):
                with self.assertRaises(SystemExit):
                    package.parse_args(["--ms-store", *flags])
        with patch.object(package.platform, "system", return_value="Darwin"), redirect_stderr(io.StringIO()):
            with self.assertRaises(SystemExit):
                package.parse_args(["--ms-store"])

    def test_windows_configure_and_cache_guard(self):
        (self.root / "sqlite3.c").touch()
        with patch.object(package, "SQLCIPHER_SOURCE", self.root), patch.object(package, "which_in", return_value="tool"), \
                patch.object(package, "run") as run:
            for store, updates in ((True, "OFF"), (False, "ON")):
                def build():
                    package.configure_and_build_windows(self.root, self.root, self.root, self.root, {}, [], store=store)
                cache = self.root / "CMakeCache.txt"
                base = "CMAKE_BUILD_TYPE:STRING=Release\nISPENTIT_RULES:BOOL=ON\nISPENTIT_DIAGNOSTICS:BOOL=OFF\n"
                consent = "ON" if store else "OFF"
                cache.write_text(base + f"ISPENTIT_UPDATES:BOOL={updates}\nISPENTIT_MS_STORE:BOOL={consent}\n")
                build()
                self.assertIn("-DISPENTIT_PACKAGE_NOTICES=ON", run.call_args_list[-2].args[0])
                self.assertIn(f"-DISPENTIT_UPDATES={updates}", run.call_args_list[-2].args[0])
                self.assertIn(f"-DISPENTIT_MS_STORE={consent}", run.call_args_list[-2].args[0])
                self.assertEqual("ispentit_msix_icons" in run.call_args.args[0], store)
                cache.write_text(base + f"ISPENTIT_UPDATES:BOOL={updates}\nISPENTIT_MS_STORE:BOOL={updates}\n")
                with self.assertRaisesRegex(SystemExit, "ISPENTIT_MS_STORE"):
                    build()
                cache.write_text(base + "ISPENTIT_UPDATES:BOOL=" + ("ON" if store else "OFF"))
                with self.assertRaisesRegex(SystemExit, "ISPENTIT_UPDATES"):
                    build()

    def test_staged_executable_must_match_channel(self):
        profile = {k: str(self.root) for k in ("SystemRoot", "LOCALAPPDATA", "USERPROFILE")}
        with patch.dict(os.environ, profile), patch.object(package.subprocess, "run") as run:
            for store in (True, False):
                for policy, consent in (("ON", "OFF"), ("OFF", "ON"), ("OFF", "OFF"),
                                        ("ON", "ON"), ("missing", "OFF"), ("OFF", "missing")):
                    path = self.root / "smoke" / "smoke.ispentit"
                    path.parent.mkdir()
                    path.write_bytes(b"synthetic")
                    output = f"GitHub updates {policy}\nStore consent {consent}\nCreated {path}\n"
                    run.return_value = subprocess.CompletedProcess([], 0, output)
                    if (policy, consent) == (("OFF", "ON") if store else ("ON", "OFF")):
                        package.windows_smoke(self.root / "stage", store=store)
                    else:
                        with self.assertRaisesRegex(SystemExit, "wrong Windows build"):
                            package.windows_smoke(self.root / "stage", store=store)
                    self.assertFalse(path.exists())

    def test_successful_pack(self):
        stage = self.root / "stage"
        stage.mkdir()
        (stage / "Licenses").mkdir()
        (stage / "item+@2x.png").write_bytes(b"asset")
        payload = b"verified"
        (stage / "Licenses/manifest.json").write_bytes(payload)

        def run_tool(cmd, env):
            if cmd[0] == "makeappx.exe":
                self.assertEqual(cmd[1], "pack")
                self.assertEqual(Path(cmd[cmd.index("/d") + 1]), stage)
                self.assertEqual((stage / "AppxManifest.xml").read_text(), package.msix_manifest("1.2.3"))
                with zipfile.ZipFile(cmd[cmd.index("/p") + 1], "w") as archive:
                    archive.writestr("Licenses/manifest.json", payload)
                    archive.writestr("item+%402x.png", b"asset")
            else:
                self.assertEqual(Path(cmd[0]).name, "ispentit_msix_icons.exe")
                self.assertTrue(Path(cmd[1]).is_file())
                self.assertEqual(Path(cmd[2]), stage / "Assets")

        with patch.object(package, "which_in", return_value="makeappx.exe"), patch.object(package, "run", run_tool):
            artifact = package.pack_msix(stage, self.root, self.root, "1.2.3", {})
            previous = artifact.read_bytes()
            (stage / "Assets").rmdir()
            payload = b"stale"
            with self.assertRaisesRegex(SystemExit, "differs"):
                package.pack_msix(stage, self.root, self.root, "1.2.3", {})
            self.assertEqual(previous, artifact.read_bytes())
        self.assertEqual(artifact, self.root / "iSpentIt-1.2.3-windows-x64.msix")

    def test_failed_pack_preserves_previous_msix(self):
        stage = self.root / "stage"
        stage.mkdir()
        previous = self.root / "iSpentIt-1.2.3-windows-x64.msix"
        previous.write_bytes(b"previous")
        with patch.object(package, "which_in", return_value=None), self.assertRaisesRegex(SystemExit, "Windows SDK"):
            package.pack_msix(stage, self.root, self.root, "1.2.3", {})
        self.assertEqual(previous.read_bytes(), b"previous")

        def fail_pack(cmd, env):
            if cmd[0] == "makeappx.exe":
                self.assertEqual(Path(cmd[cmd.index("/d") + 1]), stage)
                self.assertNotIn("/nv", cmd)
                Path(cmd[cmd.index("/p") + 1]).write_bytes(b"incomplete")
                raise subprocess.CalledProcessError(1, cmd)

        with patch.object(package, "which_in", return_value="makeappx.exe"), patch.object(package, "run", fail_pack):
            with self.assertRaises(subprocess.CalledProcessError):
                package.pack_msix(stage, self.root, self.root, "1.2.3", {})
        self.assertEqual(previous.read_bytes(), b"previous")
        self.assertEqual(list(self.root.rglob("*.msix")), [previous])


if __name__ == "__main__":
    unittest.main()
