"""Rebuild the Qt 6.8.3 source attribution catalogs from local upstream archives."""
from __future__ import annotations

import argparse
import hashlib
import json
import lzma
from pathlib import Path
import posixpath
import shutil
import tarfile
import tempfile

VERSION = "6.8.3"
ARCHIVES = {
    "qtbase": "56001b905601bb9023d399f3ba780d7fa940f3e4861e496a7c490331f49e0b80",
    "qtdeclarative": "1f03a2b8f5588b4face7da87926e9b2c1372b3a32157c52df07a75067a9db1af",
    "qtsvg": "35eb516460f00f264eb504baa253432384351cf23fb9980a5857190e8deef438",
    "qtwayland": "20fe385887d21190165a3180c17dcfc8b9a0e1da4ec76865b6334bdc709994b0",
}
EXCLUDE = {
    "android-gradle-wrapper", "android-native-style", "dejayvu", "cocoa-platform-plugin",
    "qeventdispatcher_cf", "cmake-runcmake-test-modules", "catch2", "cycle", "linuxperf",
    "valgrind", "sqlite",  # no Qt SQLite driver in the Windows or Linux inventory
}


def catalog(module: str, archive: Path) -> str:
    if hashlib.sha256(archive.read_bytes()).hexdigest() != ARCHIVES[module]:
        raise ValueError(f"Unexpected Qt source archive: {archive}")
    entries = [f"Qt {module} {VERSION} third-party notices",
               "This source catalog includes optional and platform-specific code. "
               "Some entries may not apply to your installation."]
    root = archive.name.removesuffix(".tar.xz")
    # Decompress once. The attribution records refer back to earlier archive members.
    with tempfile.TemporaryFile() as scratch, lzma.open(archive) as source:
        shutil.copyfileobj(source, scratch)
        scratch.seek(0)
        with tarfile.open(fileobj=scratch) as tar:
            return assemble(tar, module, root, entries)


def assemble(tar: tarfile.TarFile, module: str, root: str, entries: list[str]) -> str:
    def read(path: str) -> str:
        return tar.extractfile(posixpath.normpath(path)).read().decode("utf-8").replace("\r\n", "\n")

    for path in sorted(tar.getnames()):
        if not path.startswith(root + "/src/") or not path.endswith("/qt_attribution.json"):
            continue
        items = json.loads(read(path), strict=False)  # some upstream entries use literal newlines
        for item in items if isinstance(items, list) else [items]:
            if item["Id"] in EXCLUDE:
                continue
            folder = posixpath.dirname(path)
            version = item.get("Version", "")
            if item["Id"] == "libjpeg":
                # The JSON says 3.1.0. Both qjpeg binaries and the configuration say 3.0.3.
                if "LIBJPEG_TURBO_VERSION 3.0.3" not in read(folder + "/src/jconfig.h"):
                    raise ValueError("Recheck the libjpeg-turbo configuration")
                version = "3.0.3"
            entries.append(item["Name"] + (" — " + version if version else ""))
            owners = item.get("Copyright", "")
            if owners:
                entries.append("\n".join(owners) if isinstance(owners, list) else owners)
            entries.extend([item["LicenseId"],
                            f"https://github.com/qt/{module}/tree/v{VERSION}/{path[len(root)+1:]}"])
            files = item.get("LicenseFiles", [])
            if "LicenseFile" in item:
                files = [item["LicenseFile"]]
            if files:
                entries.extend(read(folder + "/" + file) for file in files)
            else:
                entries.append(read(f"{root}/LICENSES/{item['LicenseId']}.txt"))
            if item["Id"] == "freetype":
                entries.append(read(root + "/LICENSES/FTL.txt"))
    return "\n\n".join(entries).rstrip("\n") + "\n"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archives", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    for name in ARCHIVES:
        result = catalog(name, args.archives / f"{name}-everywhere-src-{VERSION}.tar.xz")
        (args.destination / f"{name}-{VERSION}.txt").write_bytes(result.encode("utf-8"))
