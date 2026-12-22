#!/usr/bin/env python3
"""Resolve the offline About resource and installed notices from one catalog."""
from __future__ import annotations

import argparse
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path


NOTICES = Path(__file__).resolve().parents[1] / "third_party" / "notices"


def encoded(value: object) -> bytes:
    return (json.dumps(value, ensure_ascii=False, indent=2) + "\n").encode("utf-8")


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


@dataclass
class Bundle:
    about: bytes
    files: dict[str, bytes]


def source_note(version: str, qt: str, platform: str) -> str:
    modules = ["qtbase", "qtshadertools", "qtdeclarative", "qtsvg"]
    if platform == "Linux":
        modules.append("qtwayland")
    base = f"https://download.qt.io/archive/qt/{qt.rsplit('.', 1)[0]}/{qt}/submodules/"
    if qt == "6.12.0":
        base = base.replace("/archive/", "/official_releases/")
    return (
        "You can rebuild iSpentIt with a modified copy of Qt and run it outside the store. "
        "You do not need the publisher’s signing credentials.\n\n"
        f"Released iSpentIt source and build scripts\nhttps://github.com/iBuiltIt/iSpentIt/tree/v{version}\n\n"
        "For a development build, use the revision shown in About and any local changes. "
        "See doc/building.md in the source tree for the dependencies and native build commands. "
        "Build and install your modified Qt in a separate folder. Configure iSpentIt in a new build "
        "directory with CMAKE_PREFIX_PATH pointing to that folder. Build the ispentit_import_experiment "
        "target and run the resulting executable with that Qt installation.\n\n"
        f"Qt {qt} source archives\n" +
        "\n".join(f"{base}{name}-everywhere-src-{qt}.tar.xz" for name in modules)
    )


def resolve(notices: Path, platform: str, qt: str, version: str, *, package: bool,
            qt_dir: Path | None = None) -> Bundle:
    catalog = json.loads((notices / "manifest.json").read_bytes())
    hashes = json.loads((notices / "sha256.json").read_bytes())
    components = catalog["components"]
    keys = catalog["common"] + catalog["qt"].get(qt, [])
    warnings = []
    if package:
        profile = catalog["profiles"].get(platform)
        if not profile or profile["qt"] != qt or qt not in catalog["qt"]:
            raise ValueError(f"No reviewed package notices for {platform} with Qt {qt}")
        keys.extend(profile["components"])
    else:
        warnings.append("This development build has not been checked against a packaged application. "
                        "Some third-party notices may be missing.")
        if qt not in catalog["qt"]:
            warnings.append(f"No third-party catalog is available for Qt {qt}.")
        if platform == "Darwin" and qt_dir:
            brew = next((p.parent for p in qt_dir.resolve().parents if p.name == "Cellar"), None)
            if brew:
                for key, entry in components.items():
                    if "package" in entry:
                        actual = (brew / "opt" / entry["package"]).resolve()
                        if actual.is_dir() and actual.name == entry.get("brew_version", entry["version"]):
                            keys.append(key)
                        else:
                            warnings.append(f"No matching Homebrew notice for {entry['name']}.")

    files = {"LICENSE.txt": (notices.parents[1] / "LICENSE").read_bytes()}
    rows = []
    if warnings:
        rows.append({"label": "Notice coverage", "text": "\n\n".join(warnings)})
    index = []
    for key in keys:
        entry = components[key]
        number = entry["version"].replace("@QT_VERSION@", qt)
        label = entry["name"] + " — " + number
        parts = [label]
        if entry.get("note"):
            parts.append(entry["note"])
        paths = []
        for name in entry["files"]:
            path = (notices / name).resolve()
            relative = path.relative_to(notices.parent.resolve()).as_posix()
            data = path.read_bytes()
            if digest(data) != hashes.get(relative):
                raise ValueError(f"Notice text changed or has no reviewed digest: {relative}")
            files[relative] = data
            paths.append(relative)
            parts.append(data.decode("utf-8"))
        index.append({"name": entry["name"], "version": number, "files": paths,
                      "note": entry.get("note", "")})
        rows.append({"label": label, "text": "\n\n".join(parts)})
    instructions = source_note(version, qt, platform)
    rows.append({"label": "Source and rebuilding — " + version, "text": instructions})
    files["rebuilding.txt"] = instructions.encode("utf-8")
    files["manifest.json"] = encoded({"platform": platform, "version": version, "components": index,
                                      "sha256": {k: digest(v) for k, v in files.items()}})
    return Bundle(encoded(rows), files)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--notices", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--qt-version", required=True)
    parser.add_argument("--platform", required=True)
    parser.add_argument("--qt-cmake-dir", type=Path, required=True)
    parser.add_argument("--app-version", required=True)
    parser.add_argument("--package", action="store_true")
    args = parser.parse_args()
    result = resolve(args.notices, args.platform, args.qt_version, args.app_version,
                     package=args.package, qt_dir=args.qt_cmake_dir)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    if not args.output.exists() or args.output.read_bytes() != result.about:
        args.output.write_bytes(result.about)


if __name__ == "__main__":
    main()
