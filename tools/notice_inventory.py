"""Check a deployed tree against the reviewed inputs to About. Never auto-approve an inventory."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import struct

from prepare_about import Bundle, NOTICES, digest, encoded, resolve

EXECUTABLE = {"Windows": "iSpentIt.exe", "Linux": "iSpentIt.bin", "Darwin": "MacOS/iSpentIt"}
OWN_LIBRARIES = {
    "Windows": {"ispentit_controls_style.dll", "qml/iSpentItControls/ispentit_controls_style.dll",
                "qml/iSpentItControls/ispentit_controls_styleplugin.dll"},
    "Linux": {"lib/libispentit_controls_style.so", "qml/iSpentItControls/libispentit_controls_styleplugin.so"},
    "Darwin": {"Frameworks/libispentit_controls_style.dylib"},
}


def macho_payload(data: bytes) -> bytes:
    """Fingerprint the file-backed sections, independent of install names and code signatures."""
    # Only the reviewed thin arm64 layout is supported. No signature or file is modified.
    if len(data) < 32 or data[:8] != bytes.fromhex("cffaedfe0c000001"):
        raise ValueError("Unreviewed Mach-O architecture")
    start, end = len(data), 0
    offset = 32
    for _ in range(struct.unpack_from("<I", data, 16)[0]):
        if offset + 8 > len(data):
            raise ValueError("Truncated Mach-O header")
        kind, size = struct.unpack_from("<II", data, offset)
        if size < 8 or offset + size > len(data):
            raise ValueError("Invalid Mach-O load command")
        if kind == 0x19:  # LC_SEGMENT_64
            if size < 72:
                raise ValueError("Invalid Mach-O segment")
            if data[offset + 8:offset + 24].rstrip(b"\0") == b"__LINKEDIT":
                end = struct.unpack_from("<Q", data, offset + 40)[0]
            count = struct.unpack_from("<I", data, offset + 64)[0]
            if 72 + 80 * count > size:
                raise ValueError("Invalid Mach-O section count")
            for section in range(count):
                position = struct.unpack_from("<I", data, offset + 72 + 80 * section + 48)[0]
                if position:
                    start = min(start, position)
        offset += size
    if not offset <= start < end <= len(data):
        raise ValueError("Unrecognized Mach-O section layout")
    return data[start:end]


def licenses(platform: str) -> str:
    return "Resources/Licenses" if platform == "Darwin" else "Licenses"


def inventory(root: Path, platform: str) -> dict:
    binaries = {}
    assets = {}
    for path in sorted(root.rglob("*")):
        name = path.relative_to(root).as_posix()
        if platform == "Darwin" and (name == "CodeResources" or "_CodeSignature" in path.relative_to(root).parts):
            continue  # stapled ticket and signature data are added after deployment
        if path.is_symlink():
            target = path.resolve(strict=True)
            target.relative_to(root.resolve())
            assets[name] = target.relative_to(root.resolve()).as_posix()
            continue
        if not path.is_file() or name.startswith(licenses(platform) + "/"):
            continue
        data = path.read_bytes()
        if name == EXECUTABLE[platform] or name in OWN_LIBRARIES[platform]:
            binaries[name] = "application"
        elif data.startswith(b"\xcf\xfa\xed\xfe"):
            binaries[name] = digest(macho_payload(data))
        elif data.startswith((b"MZ", b"\x7fELF")) or path.suffix.lower() in {".dll", ".so", ".dylib", ".exe"}:
            binaries[name] = digest(data)
        elif name in {"Info.plist", "Resources/iSpentIt_light.icns", "qt.conf", "Resources/qt.conf",
                      "iSpentIt", "uninstall"}:
            continue
        elif not name.startswith(("qml/iSpentItControls/", "share/")):
            assets[name] = digest(data)
    return {"binaries": binaries, "assetCount": len(assets),
            "assets": digest(encoded(dict(sorted(assets.items()))))}


def review(root: Path, platform: str, notices: Path = NOTICES) -> dict:
    catalog = json.loads((notices / "manifest.json").read_bytes())
    qt = catalog["profiles"][platform]["qt"]
    bundle = resolve(notices, platform, qt, "review", package=True)
    return {"qt": qt, "profile": digest(bundle.files["manifest.json"]), **inventory(root, platform)}


def check_inventory(actual: dict, expected: dict) -> None:
    if actual != expected:
        left, right = actual["binaries"], expected["binaries"]
        changes = [path for path in sorted(left.keys() | right.keys()) if left.get(path) != right.get(path)]
        changes.extend(k for k in expected if k != "binaries" and expected[k] != actual.get(k))
        raise ValueError("Unreviewed notice inventory. Check " + ", ".join(changes))


def verify_files(folder: Path, files: dict[str, bytes]) -> None:
    extra = {path.relative_to(folder).as_posix() for path in folder.rglob("*") if path.is_file()} - files.keys()
    if extra:
        raise ValueError("Unreviewed packaged notices: " + ", ".join(sorted(extra)))
    for name, data in files.items():
        path = folder / name
        if not path.is_file() or path.read_bytes() != data:
            raise ValueError(f"Missing or changed packaged notice: {name}")


def checked_bundle(root: Path, platform: str, version: str, notices: Path) -> Bundle:
    expected = json.loads((notices / f"{platform}.json").read_bytes())
    check_inventory(review(root, platform, notices), expected)
    bundle = resolve(notices, platform, expected["qt"], version, package=True)
    if bundle.about not in (root / EXECUTABLE[platform]).read_bytes():
        raise ValueError("The executable has different About notices. Rebuild the package without --skip-build.")
    return bundle


def verify(root: Path, platform: str, version: str, notices: Path = NOTICES) -> None:
    bundle = checked_bundle(root, platform, version, notices)
    verify_files(root / licenses(platform), bundle.files)


def install(root: Path, platform: str, version: str, notices: Path = NOTICES) -> None:
    bundle = checked_bundle(root, platform, version, notices)
    folder = root / licenses(platform)
    for name, data in bundle.files.items():
        path = folder / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    verify_files(folder, bundle.files)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("platform", choices=EXECUTABLE)
    parser.add_argument("stage", type=Path, help="Installed tree or macOS app Contents directory")
    args = parser.parse_args()
    print(json.dumps(review(args.stage, args.platform), indent=2))
