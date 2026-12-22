#!/usr/bin/env python3
"""Build an iSpentIt release package.

    python3 tools/package.py
    python3 tools/package.py --sign
    APPLE_NOTARY_PROFILE=machines-notary python3 tools/package.py --sign

macOS writes dist/iSpentIt.app and registers .ispentit. Without --sign it
also writes a zip. With --sign it signs with the Developer ID in the
keychain, writes a DMG, and notarizes when a notary profile or key is
already in the environment.

Windows writes dist/iSpentIt-<version>-windows-x64-setup.exe, a per-user
installer. It bundles Qt, the libraries the program imports, and the Visual
C++ runtime DLLs. --sign Authenticode-signs iSpentIt.exe and the installer
when ISPENTIT_SIGN_THUMBPRINT, ISPENTIT_SIGN_SUBJECT, or ISPENTIT_SIGN_PFX is
set. The certificate password stays in the environment.
--ms-store instead builds an unsigned x64 MSIX for Partner Center under
dist/ms-store, with GitHub updates compiled out.

Linux writes dist/iSpentIt-<version>-linux-<arch>-setup.run, a per-user
installer. It bundles Qt, the libraries the program imports, and registers
.ispentit. Run it with sh. It does not need an administrator password.

The notary password stays in the login keychain. This script does not read
or store it, and it does not upload the archive anywhere but Apple's
notary service.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import plistlib
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path
from urllib.parse import unquote

import notice_inventory


REPO = Path(__file__).resolve().parent.parent
BUNDLE_ID = "com.stefanwessels.iSpentIt"
ENTITLEMENTS = REPO / "packaging" / "macos" / "iSpentIt.entitlements"
SQLCIPHER_SOURCE = REPO / "build" / "dependencies" / "sqlcipher-build"
QT_PREFIX = Path("/opt/homebrew")
OPENSSL_ROOT = Path("/opt/homebrew/opt/openssl@3")
MACOS_14_4 = REPO / "build-package" / "macos-14.4"
DEPS_14_4 = MACOS_14_4 / "deps"
QT_14_4 = MACOS_14_4 / "qt"
# Qt's own frameworks were built for 14.4. Homebrew's other bottles may be
# newer. The plist records the highest minimum actually present in the app.
WANTED_MIN_OS = (14, 4)


def log(message: str) -> None:
    print(message, flush=True)


def shown_command(cmd: list[str]) -> str:
    redacted = []
    hide_next = False
    for arg in cmd:
        if hide_next:
            redacted.append("***")
            hide_next = False
            continue
        if arg in {"--password", "--key"} or arg.lower() == "/p":
            redacted.append(arg)
            hide_next = True
            continue
        secret = os.environ.get("ISPENTIT_SIGN_PASSWORD")
        if secret and secret in arg:
            redacted.append(arg.replace(secret, "***"))
            continue
        redacted.append(arg)
    return " ".join(redacted)


def run(cmd: list[str], cwd: Path | None = None, env: dict[str, str] | None = None) -> None:
    log("+ " + shown_command(cmd))
    subprocess.check_call(cmd, cwd=str(cwd) if cwd else None, env=env)


def capture(cmd: list[str]) -> str:
    return subprocess.check_output(cmd, text=True, errors="replace")


def read_version() -> str:
    text = (REPO / "CMakeLists.txt").read_text(encoding="utf-8")
    match = re.search(r"project\(iSpentIt VERSION ([0-9]+(?:\.[0-9]+)*)", text)
    if not match:
        raise SystemExit("could not find the iSpentIt version in CMakeLists.txt")
    return match.group(1)


def record_sha256(dist: Path, artifact: Path) -> None:
    """Keep one SHA256SUMS line per installer. Other platforms' lines stay."""
    digest = hashlib.sha256(artifact.read_bytes()).hexdigest()
    sums = dist / "SHA256SUMS"
    kept: list[str] = []
    if sums.is_file():
        for line in sums.read_text(encoding="utf-8").splitlines():
            parts = line.split()
            if len(parts) >= 2 and parts[-1].lstrip("*") == artifact.name:
                continue
            if line.strip():
                kept.append(line)
    kept.append(f"{digest}  {artifact.name}")
    sums.write_text("\n".join(kept) + "\n", encoding="utf-8")
    log(f"recorded SHA-256 for {artifact.name}")


def os_tag() -> str:
    machine = platform.machine().lower()
    arch = {"amd64": "x64", "x86_64": "x64", "arm64": "arm64", "aarch64": "arm64"}.get(machine, machine)
    system = platform.system()
    if system == "Darwin":
        return f"macos-{arch}"
    if system == "Windows":
        return f"windows-{arch}"
    if system == "Linux":
        return f"linux-{arch}"
    raise SystemExit(f"unsupported operating system {system}")


def is_macho(path: Path) -> bool:
    if not path.is_file() or path.is_symlink():
        return False
    try:
        magic = path.read_bytes()[:4]
    except OSError:
        return False
    return magic in {
        b"\xfe\xed\xfa\xce",
        b"\xfe\xed\xfa\xcf",
        b"\xce\xfa\xed\xfe",
        b"\xcf\xfa\xed\xfe",
        b"\xca\xfe\xba\xbe",
        b"\xbe\xba\xfe\xca",
    }


def iter_machos(root: Path) -> list[Path]:
    found = []
    for path in root.rglob("*"):
        if is_macho(path):
            found.append(path)
    return found


def is_system_dep(dep: str) -> bool:
    return dep.startswith(("/usr/lib/", "/System/"))


def macho_id(path: Path) -> str | None:
    lines = capture(["otool", "-D", str(path)]).splitlines()
    if len(lines) >= 2 and lines[1].strip():
        return lines[1].strip()
    return None


def otool_deps(path: Path) -> list[str]:
    deps = []
    for line in capture(["otool", "-L", str(path)]).splitlines()[1:]:
        text = line.strip()
        if not text:
            continue
        deps.append(text.split(" (compatibility version", 1)[0].strip())
    return deps


def macho_rpaths(path: Path) -> list[str]:
    lines = capture(["otool", "-l", str(path)]).splitlines()
    found = []
    pending = False
    for line in lines:
        text = line.strip()
        if text.startswith("cmd LC_RPATH"):
            pending = True
            continue
        if pending and text.startswith("path "):
            found.append(text.split(" ", 1)[1].rsplit(" (", 1)[0])
            pending = False
    return found


def parse_version(text: str) -> tuple[int, ...]:
    parts = []
    for piece in text.split("."):
        if not piece.isdigit():
            break
        parts.append(int(piece))
    return tuple(parts) if parts else (0,)


def macho_minos(path: Path) -> tuple[int, ...] | None:
    best: tuple[int, ...] | None = None
    for line in capture(["otool", "-l", str(path)]).splitlines():
        text = line.strip()
        if not text.startswith("minos "):
            continue
        version = parse_version(text.split()[1])
        if best is None or version > best:
            best = version
    return best


def format_version(version: tuple[int, ...]) -> str:
    return ".".join(str(part) for part in version)


def inside(app: Path, path: Path) -> bool:
    try:
        path.resolve().relative_to(app.resolve())
        return True
    except ValueError:
        return False


def framework_root(path: Path) -> Path | None:
    parts = path.resolve().parts
    for index, part in enumerate(parts):
        if part.endswith(".framework"):
            return Path(*parts[: index + 1])
    return None


def make_writable(path: Path) -> None:
    if path.is_symlink():
        return
    path.chmod(path.stat().st_mode | stat.S_IWUSR)


def make_tree_writable(root: Path) -> None:
    if not root.is_symlink():
        make_writable(root)
    for path in root.rglob("*"):
        if not path.is_symlink():
            make_writable(path)


def unsign(path: Path) -> None:
    subprocess.run(["codesign", "--remove-signature", str(path)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)


def rewrite_id(path: Path, install_name: str) -> None:
    make_writable(path)
    unsign(path)
    run(["install_name_tool", "-id", install_name, str(path)])


def rewrite_dep(path: Path, old: str, new: str) -> None:
    if old == new:
        return
    make_writable(path)
    unsign(path)
    run(["install_name_tool", "-change", old, new, str(path)])


def main_executable_dir(app: Path) -> Path:
    return app / "Contents" / "MacOS"


def resolve_dep(app: Path, binary: Path, dep: str) -> Path | None:
    main_dir = main_executable_dir(app)
    if dep.startswith("@executable_path/"):
        candidate = main_dir / dep.split("/", 1)[1]
        return candidate.resolve() if candidate.exists() else None
    if dep.startswith("@loader_path/"):
        candidate = binary.parent / dep.split("/", 1)[1]
        return candidate.resolve() if candidate.exists() else None
    if dep.startswith("@rpath/"):
        name = dep.split("/", 1)[1]
        # dyld searches rpaths on the loading image and on the images that
        # loaded it, including the main executable.
        owners = [binary]
        main = main_dir / "iSpentIt"
        if main.is_file() and main.resolve() != binary.resolve():
            owners.append(main)
        for owner in owners:
            for rpath in macho_rpaths(owner):
                root = rpath.replace("@executable_path", str(main_dir)).replace("@loader_path", str(owner.resolve().parent))
                candidate = Path(root) / name
                if candidate.exists():
                    return candidate.resolve()
        return None
    candidate = Path(dep)
    if candidate.is_file():
        return candidate.resolve()
    return None


def find_named(build: Path, name: str) -> Path | None:
    """Return a Mach-O for this load name. Prefer the 14.4 prefix."""
    for directory in (
        DEPS_14_4 / "lib",
        DEPS_14_4 / "openssl-3" / "lib",
        DEPS_14_4 / "openssl-4" / "lib",
        QT_14_4 / "lib",
    ):
        candidate = directory / name
        if candidate.exists() and is_macho(candidate.resolve()):
            return candidate
    for path in build.rglob(name):
        if "CMakeFiles" in path.parts:
            continue
        resolved = path.resolve()
        if is_macho(resolved):
            return path if path.is_symlink() else resolved
    brew = Path("/opt/homebrew/lib") / name
    if brew.exists() and is_macho(brew.resolve()):
        return brew
    return None


def preferred_id(app: Path, binary: Path) -> str:
    frameworks = (app / "Contents" / "Frameworks").resolve()
    resolved = binary.resolve()
    try:
        relative = resolved.relative_to(frameworks)
    except ValueError:
        current = macho_id(binary)
        return current or f"@rpath/{binary.name}"
    return f"@rpath/{relative.as_posix()}"


def bundle_outside(app: Path, src: Path, copied_from: dict[Path, Path]) -> Path:
    frameworks = app / "Contents" / "Frameworks"
    frameworks.mkdir(parents=True, exist_ok=True)
    root = framework_root(src)
    if root is not None and not inside(app, root):
        dest_root = frameworks / root.name
        previous = copied_from.get(dest_root)
        if previous is not None and previous != root.resolve():
            raise SystemExit(f"two frameworks would both be named {root.name}")
        if not dest_root.exists():
            run(["ditto", str(root), str(dest_root)])
            copied_from[dest_root] = root.resolve()
            log(f"  bundled {root.name}")
        relative = src.resolve().relative_to(root.resolve())
        dest = dest_root / relative
        if not dest.exists():
            raise SystemExit(f"copied {root.name} but {relative} is missing")
        return dest
    dest = frameworks / src.name
    previous = copied_from.get(dest)
    if previous is not None and previous != src.resolve():
        raise SystemExit(f"two libraries would both be named {src.name}")
    if not dest.exists():
        shutil.copy2(src, dest)
        copied_from[dest] = src.resolve()
        log(f"  bundled {src.name}")
    make_writable(dest)
    return dest


def ensure_dep(app: Path, build: Path, binary: Path, dep: str, copied_from: dict[Path, Path]) -> Path:
    resolved = resolve_dep(app, binary, dep)
    if resolved is not None and inside(app, resolved):
        return resolved
    if resolved is None:
        resolved = find_named(build, Path(dep).name)
    if resolved is None:
        raise SystemExit(f"{binary} depends on {dep}, and that file was not found")
    if inside(app, resolved):
        return resolved
    return bundle_outside(app, resolved, copied_from)


def frameworks_rpath(app: Path, binary: Path) -> str:
    frameworks = app / "Contents" / "Frameworks"
    relative = os.path.relpath(frameworks, binary.resolve().parent)
    if relative == ".":
        return "@loader_path"
    return "@loader_path/" + Path(relative).as_posix()


def install_name(cmd: list[str]) -> None:
    log("+ " + shown_command(cmd))
    result = subprocess.run(cmd, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode == 0:
        return
    message = (result.stdout or "").strip()
    if "do not fit" in message:
        log("left an existing install name in place because the binary has no room for a longer one")
        return
    raise SystemExit(f"command failed ({result.returncode}): {shown_command(cmd)}\n{message}")


def clean_rpaths(app: Path, binary: Path) -> None:
    make_writable(binary)
    unsign(binary)
    for rpath in list(macho_rpaths(binary)):
        if rpath.startswith("@executable_path") or rpath.startswith("@loader_path"):
            continue
        install_name(["install_name_tool", "-delete_rpath", rpath, str(binary)])
    needed = frameworks_rpath(app, binary)
    if needed not in macho_rpaths(binary):
        install_name(["install_name_tool", "-add_rpath", needed, str(binary)])


def close_bundle(app: Path, build: Path) -> None:
    pending = iter_machos(app)
    seen: set[Path] = set()
    copied_from: dict[Path, Path] = {}
    queued_frameworks: set[Path] = set()
    steps = 0
    while pending:
        binary = pending.pop(0)
        real = binary.resolve()
        steps += 1
        if steps > 5000:
            raise SystemExit("dependency walk did not finish")
        if real in seen or not is_macho(real):
            continue
        seen.add(real)
        make_writable(real)
        unsign(real)
        own = macho_id(real)
        for dep in otool_deps(real):
            if not dep or dep == own or is_system_dep(dep):
                continue
            target = ensure_dep(app, build, real, dep, copied_from).resolve()
            new_id = preferred_id(app, target)
            if macho_id(target) != new_id:
                rewrite_id(target, new_id)
            if dep != new_id:
                rewrite_dep(real, dep, new_id)
            root = framework_root(target)
            if root is not None and inside(app, root) and root not in queued_frameworks:
                queued_frameworks.add(root)
                for extra in iter_machos(root):
                    if extra.resolve() not in seen:
                        pending.append(extra)
            elif target not in seen:
                pending.append(target)
        clean_rpaths(app, real)
    assert_closed(app)


def assert_closed(app: Path) -> None:
    for binary in iter_machos(app):
        own = macho_id(binary)
        for dep in otool_deps(binary):
            if not dep or dep == own or is_system_dep(dep):
                continue
            if dep.startswith(("/opt/homebrew", "/usr/local")):
                raise SystemExit(f"{binary} still links an outside library: {dep}")
            resolved = resolve_dep(app, binary, dep)
            if resolved is None or not inside(app, resolved):
                raise SystemExit(f"{binary} still links an outside library: {dep}")
        for rpath in macho_rpaths(binary):
            if rpath.startswith("@executable_path") or rpath.startswith("@loader_path"):
                continue
            raise SystemExit(f"{binary} still has an outside rpath: {rpath}")


def highest_minos(app: Path) -> tuple[int, ...]:
    best: tuple[int, ...] = (0,)
    for binary in iter_machos(app):
        version = macho_minos(binary)
        if version is not None and version > best:
            best = version
    if best == (0,):
        raise SystemExit("could not read a macOS minimum from the app")
    return best


# Expected Finder registration in packaging/macos/Info.plist.in. The first
# identifier is the imported type that maps the filename extension.
STATEMENT_CONTENT_TYPES = {
    "qif": ("com.intuit.qif", "com.quicken.qif"),
    "ofx": ("public.ofx",),
    "qfx": ("com.intuit.qfx", "com.quicken.qfx"),
    "qbo": ("com.stefanwessels.ispentit.import.qbo",),
    "aso": ("com.stefanwessels.ispentit.import.aso",),
}


def assert_ispentit_document(info: dict) -> None:
    types = info.get("CFBundleDocumentTypes") or []
    exported = info.get("UTExportedTypeDeclarations") or []
    imported = info.get("UTImportedTypeDeclarations") or []
    extensions: list[str] = []
    for item in exported:
        tags = item.get("UTTypeTagSpecification") or {}
        extensions.extend(tags.get("public.filename-extension") or [])
    owns = any(
        "com.stefanwessels.ispentit.file" in (item.get("LSItemContentTypes") or [])
        and item.get("LSHandlerRank") == "Owner"
        for item in types
    )
    imported_types = {
        extension: item["UTTypeIdentifier"]
        for item in imported
        for extension in item.get("UTTypeTagSpecification", {}).get("public.filename-extension", [])
    }
    alternate = {
        extension: tuple(item.get("LSItemContentTypes", []))
        for item in types
        if item.get("LSHandlerRank") == "Alternate"
        for extension in item.get("CFBundleTypeExtensions", [])
    }
    if extensions != ["ispentit", "spentit"] or not owns:
        raise SystemExit("the app did not register .ispentit")
    expected_imported = {extension: identifiers[0] for extension, identifiers in STATEMENT_CONTENT_TYPES.items()}
    if imported_types != expected_imported or alternate != STATEMENT_CONTENT_TYPES:
        raise SystemExit("the app did not register the expected statement content types as alternate handlers")


def patch_info_plist(app: Path, version: str, minimum: tuple[int, ...]) -> None:
    path = app / "Contents" / "Info.plist"
    with path.open("rb") as handle:
        info = plistlib.load(handle)
    info["CFBundleIdentifier"] = BUNDLE_ID
    info["CFBundleDisplayName"] = "iSpentIt"
    info["CFBundleVersion"] = version
    info["CFBundleShortVersionString"] = version
    info["LSMinimumSystemVersion"] = format_version(minimum)
    info["NSHighResolutionCapable"] = True
    info["LSApplicationCategoryType"] = "public.app-category.finance"
    assert_ispentit_document(info)
    with path.open("wb") as handle:
        plistlib.dump(info, handle)
    log(f"minimum macOS {format_version(minimum)}")
    if minimum > WANTED_MIN_OS:
        raise SystemExit(
            f"the app requires macOS {format_version(minimum)}. "
            "Rebuild the 14.4 libraries with python3 tools/build_macos_14_4.py."
        )


def developer_id(explicit: str | None) -> str:
    if explicit:
        return explicit
    text = capture(["security", "find-identity", "-v", "-p", "codesigning"])
    found = []
    for line in text.splitlines():
        if "Developer ID Application:" not in line:
            continue
        start = line.find('"')
        end = line.rfind('"')
        if start != -1 and end > start:
            found.append(line[start + 1:end])
    if len(found) == 1:
        return found[0]
    if not found:
        raise SystemExit("no Developer ID Application certificate in the keychain. Pass --identity or install the certificate.")
    raise SystemExit("more than one Developer ID Application certificate:\n" + "\n".join(found) + "\nPass --identity.")


def sign_path(path: Path, identity: str | None, entitlements: Path | None = None) -> None:
    if identity is None:
        run(["codesign", "--force", "--sign", "-", str(path)])
        return
    cmd = ["codesign", "--force", "--options", "runtime", "--timestamp", "--sign", identity]
    if entitlements is not None:
        cmd.extend(["--entitlements", str(entitlements)])
    cmd.append(str(path))
    run(cmd)


def sign_app(app: Path, identity: str | None) -> None:
    run(["xattr", "-cr", str(app)])
    main = app / "Contents" / "MacOS" / "iSpentIt"
    loose = []
    frameworks = []
    for path in app.rglob("*"):
        if not path.is_dir() or path.is_symlink() or not path.name.endswith(".framework"):
            continue
        if any(part.endswith(".framework") for part in path.relative_to(app).parts[:-1]):
            continue
        frameworks.append(path)
    for binary in iter_machos(app):
        if binary.resolve() == main.resolve():
            continue
        if any(part.endswith(".framework") for part in binary.parts):
            continue
        loose.append(binary)
    loose.sort(key=lambda path: len(path.parts), reverse=True)
    frameworks.sort(key=lambda path: len(path.parts), reverse=True)
    for binary in loose:
        sign_path(binary, identity)
    for framework in frameworks:
        sign_path(framework, identity)
    entitlements = ENTITLEMENTS if identity is not None else None
    sign_path(app, identity, entitlements)
    run(["codesign", "--verify", "--strict", "--verbose=2", str(app)])


def assert_arm64(app: Path) -> None:
    text = capture(["lipo", "-archs", str(app / "Contents" / "MacOS" / "iSpentIt")])
    arches = text.split()
    if arches != ["arm64"]:
        raise SystemExit(f"iSpentIt architectures are {arches}. This package is Apple Silicon.")


def reset_package_build(build: Path) -> None:
    """Drop a CMake cache that still points at Homebrew. Keep the 14.4 libraries."""
    if not build.exists():
        return
    cache = build / "CMakeCache.txt"
    if not cache.is_file():
        return
    text = cache.read_text(encoding="utf-8", errors="replace")
    qt_line = next((line for line in text.splitlines() if line.startswith("Qt6_DIR:")), "")
    if str(QT_14_4) in qt_line:
        return
    for child in build.iterdir():
        if child.name == "macos-14.4":
            continue
        if child.is_dir():
            shutil.rmtree(child)
        else:
            child.unlink()


def configure_and_build(build: Path, extra: list[str]) -> None:
    if not (SQLCIPHER_SOURCE / "sqlite3.c").is_file():
        raise SystemExit(
            "SQLCipher source is missing. From the repository root, run the prepare step in doc/building.md."
        )
    qt_prefix = QT_14_4 if (QT_14_4 / "lib" / "cmake" / "Qt6" / "Qt6Config.cmake").is_file() else None
    openssl_root = DEPS_14_4 / "openssl-3" if (DEPS_14_4 / "openssl-3" / "lib").is_dir() else None
    if qt_prefix is None or openssl_root is None:
        raise SystemExit("The 14.4 Qt build is missing. Run python3 tools/build_macos_14_4.py")
    if shutil.which("ninja") is None:
        raise SystemExit("ninja is required to package on macOS.")
    reset_package_build(build)
    cmake = [
        "cmake", "-S", str(REPO), "-B", str(build), "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DISPENTIT_PACKAGE_NOTICES=ON",
        "-DCMAKE_OSX_DEPLOYMENT_TARGET=14.4",
        f"-DCMAKE_PREFIX_PATH={qt_prefix};{DEPS_14_4};{openssl_root}",
        "-DCMAKE_IGNORE_PREFIX_PATH=/opt/homebrew",
        f"-DQt6_DIR={qt_prefix}/lib/cmake/Qt6",
        f"-DOPENSSL_ROOT_DIR={openssl_root}",
        "-DISPENTIT_STORAGE_PROTOTYPE=ON",
        "-DISPENTIT_IMPORT_WORKFLOW=ON",
        "-DISPENTIT_IMPORT_UI=ON",
        "-DISPENTIT_RULES=ON",
        "-DISPENTIT_UPDATES=ON",
        "-DISPENTIT_DIAGNOSTICS=OFF",
        f"-DISPENTIT_SQLCIPHER_SOURCE={SQLCIPHER_SOURCE}",
        *extra,
    ]
    pkg_config = os.pathsep.join([
        str(DEPS_14_4 / "lib" / "pkgconfig"),
        str(openssl_root / "lib" / "pkgconfig"),
    ])
    run(cmake, env={**os.environ, "PKG_CONFIG_LIBDIR": pkg_config, "PKG_CONFIG_PATH": pkg_config})
    cache = (build / "CMakeCache.txt").read_text(encoding="utf-8")
    if "ISPENTIT_DIAGNOSTICS:BOOL=ON" in cache:
        raise SystemExit("refusing to package a diagnostics build")
    if "ISPENTIT_RULES:BOOL=ON" not in cache:
        raise SystemExit("refusing to package without rules")
    if "ISPENTIT_UPDATES:BOOL=ON" not in cache:
        raise SystemExit("refusing to package without update checks")
    qt_line = next((line for line in cache.splitlines() if line.startswith("Qt6_DIR:")), "")
    if str(qt_prefix) not in qt_line:
        raise SystemExit("the package build did not select the 14.4 Qt")
    run(["cmake", "--build", str(build), "--target", "ispentit_macos_bundle", "--parallel", "2"])


def built_app(build: Path) -> Path:
    for candidate in (build / "local-app" / "iSpentIt.app", build / "local-app" / "Release" / "iSpentIt.app"):
        if (candidate / "Contents" / "MacOS" / "iSpentIt").is_file():
            return candidate
    raise SystemExit("the package build did not produce local-app/iSpentIt.app")


def deploy_qt(app: Path, build: Path) -> None:
    deploy = str(QT_14_4 / "bin" / "macdeployqt")
    if not Path(deploy).is_file():
        raise SystemExit("macdeployqt was not found in the 14.4 Qt build")
    libpaths = [
        QT_14_4 / "lib",
        DEPS_14_4 / "lib",
        DEPS_14_4 / "openssl-3" / "lib",
        DEPS_14_4 / "openssl-4" / "lib",
        build / "src" / "ui",
        build / "src" / "ui" / "controls",
    ]
    command = [
        deploy, str(app),
        f"-qmldir={REPO / 'src' / 'ui'}",
        f"-qmldir={REPO / 'src' / 'ui' / 'controls'}",
        "-always-overwrite", "-no-strip",
    ]
    command.extend(f"-libpath={path}" for path in libpaths if path.is_dir())
    log("+ " + shown_command(command))
    result = subprocess.run(command, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    log_path = app.parent / "deployment.log"
    log_path.write_text(result.stdout or "", encoding="utf-8")
    if result.returncode != 0 or "ERROR:" in (result.stdout or ""):
        tail = "\n".join((result.stdout or "").splitlines()[-40:])
        raise SystemExit(f"Qt deployment failed. See {log_path}\n{tail}")
    cocoa = app / "Contents" / "PlugIns" / "platforms" / "libqcocoa.dylib"
    if not cocoa.is_file():
        raise SystemExit("the Cocoa platform plugin was not copied into the app")


def write_qt_conf_if_missing(app: Path) -> None:
    path = app / "Contents" / "Resources" / "qt.conf"
    if path.is_file():
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(
        "[Paths]\nPlugins = PlugIns\nImports = Resources/qml\nQmlImports = Resources/qml\n",
        encoding="utf-8",
    )


def strip_main(app: Path, dsym: Path) -> None:
    main = app / "Contents" / "MacOS" / "iSpentIt"
    if dsym.exists():
        shutil.rmtree(dsym)
    run(["dsymutil", str(main), "-o", str(dsym)])
    run(["strip", "-x", str(main)])


def clean_env(home: Path) -> dict[str, str]:
    user = os.environ.get("USER") or os.environ.get("LOGNAME") or "ispentit"
    return {
        "HOME": str(home),
        "TMPDIR": str(home / "tmp"),
        "PATH": "/usr/bin:/bin:/usr/sbin:/sbin",
        "USER": user,
        "LOGNAME": user,
        "SHELL": "/bin/zsh",
        "LANG": os.environ.get("LANG", "en_US.UTF-8"),
        "LC_ALL": os.environ.get("LC_ALL", "en_US.UTF-8"),
        "QT_QPA_PLATFORM": "cocoa",
    }


def smoke_create(app: Path) -> None:
    home = Path(tempfile.mkdtemp(prefix="ispentit-smoke-"))
    try:
        (home / "tmp").mkdir()
        (home / "Documents").mkdir()
        log("launching the packaged app with Homebrew hidden")
        try:
            result = subprocess.run(
                [str(app / "Contents" / "MacOS" / "iSpentIt"), "--smoke-create"],
                env=clean_env(home),
                cwd=str(home),
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                timeout=90,
                check=False,
            )
        except subprocess.TimeoutExpired as exc:
            output = exc.stdout or ""
            if isinstance(output, bytes):
                output = output.decode("utf-8", "replace")
            raise SystemExit("clean launch timed out\n" + "\n".join(output.splitlines()[-40:])) from exc
        text = result.stdout or ""
        (app.parent / "smoke-create.log").write_text(text, encoding="utf-8")
        created = [line[8:] for line in text.splitlines() if line.startswith("Created ")]
        if result.returncode != 0 or not created:
            tail = "\n".join(text.splitlines()[-40:])
            raise SystemExit(f"clean launch failed ({result.returncode})\n{tail}")
        path = Path(created[-1])
        if not path.is_file() or path.stat().st_size <= 0:
            raise SystemExit(f"create reported success but {path} is missing")
        log(f"clean launch created a file ({path.stat().st_size} bytes)")
    finally:
        shutil.rmtree(home, ignore_errors=True)


def notary_args() -> list[str] | None:
    profile = os.environ.get("APPLE_NOTARY_PROFILE")
    if profile:
        return ["--keychain-profile", profile]
    key = os.environ.get("APPLE_NOTARY_KEY")
    key_id = os.environ.get("APPLE_NOTARY_KEY_ID")
    issuer = os.environ.get("APPLE_NOTARY_ISSUER")
    if key and key_id and issuer:
        return ["--key", key, "--key-id", key_id, "--issuer", issuer]
    apple_id = os.environ.get("APPLE_ID")
    team = os.environ.get("APPLE_TEAM_ID")
    password = os.environ.get("APPLE_APP_PASSWORD")
    if apple_id and team and password:
        return ["--apple-id", apple_id, "--team-id", team, "--password", password]
    return None


def notarize(archive: Path) -> bool:
    creds = notary_args()
    if creds is None:
        log("signed. Notarization was skipped.")
        log("Set APPLE_NOTARY_PROFILE to the machines-notary keychain label, then run again with --sign.")
        return False
    run(["xcrun", "notarytool", "submit", str(archive), *creds, "--wait"])
    return True


def staple(path: Path) -> None:
    run(["xcrun", "stapler", "staple", str(path)])
    run(["xcrun", "stapler", "validate", str(path)])


def make_dmg(app: Path, archive: Path, identity: str, volume_name: str) -> None:
    staging = app.parent / f".{app.stem}-dmg"
    if staging.exists():
        shutil.rmtree(staging)
    staging.mkdir()
    run(["ditto", str(app), str(staging / app.name)])
    (staging / "Applications").symlink_to("/Applications")
    if archive.exists():
        archive.unlink()
    run([
        "diskutil", "image", "create", "from",
        "--format", "UDZO",
        "--volumeName", volume_name,
        str(staging),
        str(archive),
    ])
    shutil.rmtree(staging)
    run(["codesign", "--force", "--timestamp", "--sign", identity, str(archive)])
    if notarize(archive):
        staple(archive)
        log(f"notarized {archive.name}")


def zip_app(app: Path, archive: Path) -> None:
    if archive.exists():
        archive.unlink()
    run(["ditto", "-c", "-k", "--keepParent", str(app), str(archive)])
    log(f"wrote {archive.name}")


def notarize_app_then_dmg(app: Path, dmg: Path, identity: str, version: str) -> None:
    if notary_args() is None:
        make_dmg(app, dmg, identity, f"iSpentIt {version}")
        return
    holding = app.parent / f".{app.stem}-notarize.zip"
    zip_app(app, holding)
    try:
        if not notarize(holding):
            return
        staple(app)
        log("stapled iSpentIt.app")
    finally:
        holding.unlink(missing_ok=True)
    make_dmg(app, dmg, identity, f"iSpentIt {version}")
    run(["spctl", "--assess", "--type", "execute", "--verbose=4", str(app)])


def package_macos(args: argparse.Namespace) -> None:
    version = read_version()
    tag = os_tag()
    build = args.build_dir if args.build_dir.is_absolute() else (Path.cwd() / args.build_dir).resolve()
    dist = args.dist if args.dist.is_absolute() else (Path.cwd() / args.dist).resolve()
    dist.mkdir(parents=True, exist_ok=True)
    marker = dist / "INCOMPLETE"
    marker.write_text("Packaging has not completed. Do not distribute this directory.\n", encoding="utf-8")
    identity = developer_id(args.identity) if args.sign else None
    if identity:
        log(f"signing with {identity}")
    if not args.skip_build:
        configure_and_build(build, args.cmake_args)
    source = built_app(build)
    app = dist / "iSpentIt.app"
    if app.exists():
        shutil.rmtree(app)
    run(["ditto", str(source), str(app)])
    deploy_qt(app, build)
    for path in iter_machos(app):
        make_writable(path)
        unsign(path)
    close_bundle(app, build)
    make_tree_writable(app)
    minimum = highest_minos(app)
    patch_info_plist(app, version, minimum)
    write_qt_conf_if_missing(app)
    assert_arm64(app)
    strip_main(app, dist / f"iSpentIt-{version}-{tag}.dSYM")
    notice_inventory.install(app / "Contents", "Darwin", version)
    sign_app(app, identity)
    notice_inventory.verify(app / "Contents", "Darwin", version)
    if args.smoke:
        smoke_create(app)
    stem = f"iSpentIt-{version}-{tag}"
    if args.sign:
        assert identity is not None
        notarize_app_then_dmg(app, dist / f"{stem}.dmg", identity, version)
        record_sha256(dist, dist / f"{stem}.dmg")
    else:
        archive = dist / f"{stem}.zip"
        zip_app(app, archive)
        record_sha256(dist, archive)
    marker.unlink()
    log(f"package ready in {dist}")


# Fallback recorded in doc/windows-development-setup.md. OPENSSL_ROOT_DIR overrides it.
DOCUMENTED_OPENSSL = Path(r"C:\Users\swessels\develop\github\external\vcpkg\installed\x64-windows")
DLL_NAME = re.compile(r"[A-Za-z0-9_.+-]+\.dll\Z", re.IGNORECASE)
SYSTEM_DLL_PREFIXES = ("api-ms-win-", "ext-ms-")
# App-local copies. These names also exist in System32 after the redistributable is installed.
CRT_DLLS = {
    "vcruntime140.dll",
    "vcruntime140_1.dll",
    "msvcp140.dll",
    "msvcp140_1.dll",
    "msvcp140_2.dll",
    "msvcp140_atomic_wait.dll",
    "msvcp140_codecvt_ids.dll",
    "concrt140.dll",
    "vccorlib140.dll",
}


def which_in(name: str, env: dict[str, str]) -> str | None:
    return shutil.which(name, path=env.get("PATH"))


def find_vcvars() -> Path:
    program_files_x86 = os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")
    vswhere = Path(program_files_x86) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
    if vswhere.is_file():
        text = subprocess.check_output(
            [str(vswhere), "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
             "-find", r"VC\Auxiliary\Build\vcvars64.bat"],
            text=True, errors="replace",
        )
        for line in text.splitlines():
            path = Path(line.strip())
            if path.is_file():
                return path
    fallback = Path(r"C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat")
    if fallback.is_file():
        return fallback
    raise SystemExit(
        "Visual Studio x64 build tools were not found. Use the Developer PowerShell in "
        "doc/windows-development-setup.md, then rerun."
    )


def environment_from_batch(command: str) -> dict[str, str] | None:
    result = subprocess.run(
        ["cmd", "/d", "/c", command],
        text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, errors="replace", check=False,
    )
    if result.returncode != 0:
        return None
    env: dict[str, str] = {}
    for line in result.stdout.splitlines():
        if "=" not in line:
            continue
        key, value = line.split("=", 1)
        if not key or key.startswith("="):
            continue
        # cmd can preserve the spelling "Path". Python's plain dict is case-sensitive.
        env["PATH" if key.upper() == "PATH" else key] = value
    if which_in("cl", env) is None:
        return None
    return env


def load_msvc_env() -> dict[str, str]:
    if which_in("cl", dict(os.environ)) is not None:
        log("using the MSVC compiler already on PATH")
        return dict(os.environ)
    vcvars = find_vcvars()
    pinned = environment_from_batch(f'"{vcvars}" -vcvars_ver=14.44 >nul && set')
    if pinned is not None:
        log("using the MSVC 14.44 toolset")
        return pinned
    default = environment_from_batch(f'"{vcvars}" >nul && set')
    if default is None:
        raise SystemExit(f"could not initialize the MSVC environment from {vcvars}")
    log("MSVC 14.44 was not available. Using the default Visual Studio toolset.")
    return default


def windows_qt() -> Path:
    candidates: list[Path] = []
    for variable in ("CMAKE_PREFIX_PATH", "Qt6_DIR"):
        raw = os.environ.get(variable)
        if not raw:
            continue
        candidates.extend(Path(part) for part in raw.split(os.pathsep) if part)
    candidates.append(Path.home() / ".local" / "ispentit-deps" / "qt" / "6.8.3" / "msvc2022_64")
    seen: list[Path] = []
    for path in candidates:
        if (path / "bin" / "windeployqt.exe").is_file():
            return path
        if path.name == "Qt6":
            prefix = path.parents[2] if len(path.parents) > 2 else None
            if prefix is not None and (prefix / "bin" / "windeployqt.exe").is_file():
                return prefix
        seen.append(path)
    raise SystemExit(
        "Qt 6.8 for MSVC was not found. Set CMAKE_PREFIX_PATH to the Qt prefix "
        "(the directory that contains bin\\windeployqt.exe).\n"
        + "\n".join(str(path) for path in seen)
    )


def windows_openssl() -> Path:
    candidates: list[Path] = []
    if os.environ.get("OPENSSL_ROOT_DIR"):
        candidates.append(Path(os.environ["OPENSSL_ROOT_DIR"]))
    candidates.append(DOCUMENTED_OPENSSL)
    for path in candidates:
        if (path / "bin" / "libcrypto-3-x64.dll").is_file() or (path / "lib" / "libcrypto.lib").is_file():
            return path
    raise SystemExit(
        "OpenSSL 3 was not found. Set OPENSSL_ROOT_DIR to the prefix that contains bin\\libcrypto-3-x64.dll."
    )


def windows_pcre2() -> Path:
    candidates: list[Path] = []
    if os.environ.get("ISPENTIT_PCRE2_ROOT"):
        candidates.append(Path(os.environ["ISPENTIT_PCRE2_ROOT"]))
    candidates.append(Path.home() / ".local" / "ispentit-deps" / "pcre2-10.49")
    for path in candidates:
        if (path / "include" / "pcre2.h").is_file():
            return path
    raise SystemExit(
        "PCRE2 10.49 was not found. Set ISPENTIT_PCRE2_ROOT to the prefix that contains include\\pcre2.h."
    )


def crt_directories(env: dict[str, str]) -> list[Path]:
    roots: list[Path] = []
    raw = env.get("VCToolsRedistDir")
    if raw:
        roots.append(Path(raw))
    compiler = which_in("cl", env)
    if compiler:
        for parent in Path(compiler).resolve().parents:
            if parent.name.lower() == "vc":
                roots.append(parent / "Redist" / "MSVC")
                break
    found: list[Path] = []
    seen: set[Path] = set()
    for root in roots:
        if not root.exists():
            continue
        candidates = [root] if (root / "vcruntime140.dll").is_file() else []
        candidates.extend(path for path in root.glob("**/Microsoft.VC*.CRT") if path.is_dir())
        for path in candidates:
            resolved = path.resolve()
            parts = {part.lower() for part in path.parts}
            if resolved in seen or "x64" not in parts or "onecore" in parts:
                continue
            if not any(child.is_file() and child.name.lower() == "vcruntime140.dll" for child in path.iterdir()):
                continue
            seen.add(resolved)
            found.append(path)
    return found


def configure_and_build_windows(build: Path, qt: Path, openssl: Path, pcre2: Path,
                                env: dict[str, str], extra: list[str], *, store: bool) -> None:
    if not (SQLCIPHER_SOURCE / "sqlite3.c").is_file():
        raise SystemExit("SQLCipher source is missing. From the repository root, run the prepare step in doc/building.md.")
    for tool in ("cmake", "ninja"):
        if which_in(tool, env) is None:
            raise SystemExit(f"{tool} is required to package on Windows.")
    output = build / "app"
    updates = "OFF" if store else "ON"
    store_build = "ON" if store else "OFF"
    cmake = [
        "cmake", "-S", str(REPO), "-B", str(build), "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DISPENTIT_PACKAGE_NOTICES=ON",
        f"-DCMAKE_PREFIX_PATH={qt}",
        f"-DOPENSSL_ROOT_DIR={openssl}",
        f"-DISPENTIT_PCRE2_ROOT={pcre2}",
        "-DISPENTIT_STORAGE_PROTOTYPE=ON",
        "-DISPENTIT_IMPORT_WORKFLOW=ON",
        "-DISPENTIT_IMPORT_UI=ON",
        "-DISPENTIT_RULES=ON",
        f"-DISPENTIT_UPDATES={updates}",
        f"-DISPENTIT_MS_STORE={store_build}",
        "-DISPENTIT_DIAGNOSTICS=OFF",
        f"-DISPENTIT_SQLCIPHER_SOURCE={SQLCIPHER_SOURCE}",
        f"-DISPENTIT_APPLICATION_OUTPUT_DIRECTORY={output}",
        *extra,
    ]
    run(cmake, env=env)
    cache = (build / "CMakeCache.txt").read_text(encoding="utf-8", errors="replace").splitlines()
    for setting in ("CMAKE_BUILD_TYPE:STRING=Release", "ISPENTIT_DIAGNOSTICS:BOOL=OFF",
                    "ISPENTIT_RULES:BOOL=ON", f"ISPENTIT_UPDATES:BOOL={updates}",
                    f"ISPENTIT_MS_STORE:BOOL={store_build}"):
        if setting not in cache:
            raise SystemExit(f"Windows packaging requires {setting}")
    targets = ["ispentit_import_experiment", "ispentit_controls_styleplugin"]
    if store:
        targets.append("ispentit_msix_icons")
    run(["cmake", "--build", str(build), "--target", *targets, "--parallel", "2"], env=env)


def built_windows_exe(build: Path) -> Path:
    output = build / "app"
    for candidate in (output / "iSpentIt.exe", output / "Release" / "iSpentIt.exe"):
        if candidate.is_file():
            return candidate
    raise SystemExit("the package build did not produce app/iSpentIt.exe")


def deploy_controls_style(stage: Path, build: Path) -> None:
    """The button style is selected from C++ and is not a QML import windeployqt scans."""
    module = build / "src" / "ui" / "controls" / "iSpentItControls"
    plugin = module / "ispentit_controls_styleplugin.dll"
    if not plugin.is_file():
        found = [path for path in build.rglob("ispentit_controls_styleplugin.dll") if path.is_file()]
        if not found:
            raise SystemExit("the iSpentItControls plugin was not built")
        plugin = found[0]
    dest = stage / "qml" / "iSpentItControls"
    dest.mkdir(parents=True, exist_ok=True)
    if module.is_dir():
        for path in module.iterdir():
            if not path.is_file():
                continue
            if path.suffix.lower() in {".qml", ".dll"} or path.name in {"qmldir", "ispentit_controls_style.qmltypes"}:
                shutil.copy2(path, dest / path.name)
    if not (dest / plugin.name).is_file():
        shutil.copy2(plugin, dest / plugin.name)
    style = build / "src" / "ui" / "ispentit_controls_style.dll"
    if not style.is_file():
        raise SystemExit("ispentit_controls_style.dll was not built")
    shutil.copy2(style, stage / style.name)
    shutil.copy2(style, dest / style.name)
    if not (dest / "qmldir").is_file():
        raise SystemExit("iSpentItControls qmldir was not staged")


def deploy_qt_windows(stage: Path, qt: Path, env: dict[str, str]) -> None:
    deploy = qt / "bin" / "windeployqt.exe"
    command = [
        str(deploy), "--release", "--compiler-runtime", "--no-translations",
        f"--qmldir={REPO / 'src' / 'ui'}",
        f"--qmldir={REPO / 'src' / 'ui' / 'controls'}",
        str(stage / "iSpentIt.exe"),
    ]
    deploy_env = dict(env)
    deploy_env["PATH"] = str(qt / "bin") + os.pathsep + deploy_env.get("PATH", "")
    log("+ " + shown_command(command))
    result = subprocess.run(command, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=deploy_env, errors="replace")
    log_path = stage.parent / "deployment.log"
    log_path.write_text(result.stdout or "", encoding="utf-8")
    output = result.stdout or ""
    if result.returncode != 0 or "ERROR:" in output:
        tail = "\n".join(output.splitlines()[-40:])
        raise SystemExit(f"Qt deployment failed. See {log_path}\n{tail}")
    for extra in stage.glob("vc_redist*.exe"):
        extra.unlink()
    for tooling in list(stage.rglob("qmldbg_*.dll")):
        tooling.unlink()
    for tooling_dir in list(stage.rglob("qmltooling")):
        if tooling_dir.is_dir():
            shutil.rmtree(tooling_dir)
    if not any(stage.rglob("qwindows.dll")):
        raise SystemExit("the Windows platform plugin was not copied into the app")


def pe_imports(path: Path, env: dict[str, str]) -> list[str]:
    try:
        text = subprocess.check_output(
            ["dumpbin", "/dependents", "/nologo", str(path)],
            text=True, errors="replace", env=env,
        )
    except subprocess.CalledProcessError as exc:
        raise SystemExit(f"dumpbin failed for {path.name}") from exc
    return [line.strip() for line in text.splitlines() if DLL_NAME.fullmatch(line.strip())]


def find_named_dll(name: str, directories: list[Path]) -> Path | None:
    wanted = name.lower()
    for directory in directories:
        if not directory.is_dir():
            continue
        direct = directory / name
        if direct.is_file():
            return direct
        for candidate in directory.iterdir():
            if candidate.is_file() and candidate.name.lower() == wanted:
                return candidate
    return None


def bundle_windows_dependencies(stage: Path, search: list[Path], env: dict[str, str]) -> None:
    if which_in("dumpbin", env) is None:
        raise SystemExit("dumpbin is required to check the Windows package. Use the Visual Studio developer environment.")
    system32 = Path(os.environ["SystemRoot"]) / "System32"
    pending = [path for path in [stage / "iSpentIt.exe", *stage.rglob("*")] if path.is_file() and path.suffix.lower() in {".exe", ".dll"}]
    seen: set[Path] = set()
    copied: list[str] = []
    missing: list[str] = []
    while pending:
        binary = pending.pop()
        resolved = binary.resolve()
        if resolved in seen:
            continue
        seen.add(resolved)
        for name in pe_imports(binary, env):
            key = name.lower()
            if key.startswith(SYSTEM_DLL_PREFIXES):
                continue
            if (stage / name).is_file() or any(path.name.lower() == key for path in stage.iterdir() if path.is_file()):
                continue
            if key not in CRT_DLLS and (system32 / name).is_file():
                continue
            source = find_named_dll(name, search)
            if source is None:
                missing.append(f"{binary.name} -> {name}")
                continue
            dest = stage / source.name
            shutil.copy2(source, dest)
            copied.append(dest.name)
            pending.append(dest)
    if missing:
        raise SystemExit("missing Windows libraries:\n" + "\n".join(sorted(set(missing))))
    if copied:
        log("bundled " + ", ".join(sorted(set(copied))))


def check_windows_manifest(exe: Path, env: dict[str, str]) -> None:
    # Inspect the linked EXE, including the linker's UAC settings, before signing.
    with tempfile.TemporaryDirectory() as work:
        manifest = Path(work) / "embedded.manifest"
        run(["mt.exe", "-nologo", f"-inputresource:{exe};#1", f"-out:{manifest}"], env=env)
        root = ET.parse(manifest).getroot()
    ns = {"v3": "urn:schemas-microsoft-com:asm.v3", "ws": "http://schemas.microsoft.com/SMI/2016/WindowsSettings"}
    dpi = root.findall("v3:application/v3:windowsSettings/ws:dpiAwareness", ns)
    if len(dpi) != 1 or dpi[0].text != "PerMonitorV2":
        raise SystemExit("iSpentIt.exe must declare PerMonitorV2 DPI awareness")
    levels = root.findall("v3:trustInfo/v3:security/v3:requestedPrivileges/v3:requestedExecutionLevel", ns)
    if len(levels) != 1 or levels[0].attrib != {"level": "asInvoker", "uiAccess": "false"}:
        raise SystemExit("iSpentIt.exe must run asInvoker with uiAccess=false")


def assert_release_x64(stage: Path, env: dict[str, str]) -> None:
    exe = stage / "iSpentIt.exe"
    headers = subprocess.check_output(["dumpbin", "/headers", "/nologo", str(exe)], text=True, errors="replace", env=env)
    if "8664 machine (x64)" not in headers:
        raise SystemExit("iSpentIt.exe is not an x64 build. This installer is x64.")
    imports = pe_imports(exe, env)
    if any(re.fullmatch(r"qt6\w+d\.dll", name, re.IGNORECASE) for name in imports):
        raise SystemExit("refusing to package a debug build")
    if not any(name.lower().startswith("qt6") for name in imports):
        raise SystemExit("iSpentIt.exe does not import Qt. Deployment did not see the release program.")
    check_windows_manifest(exe, env)


def sign_arguments(env: dict[str, str]) -> list[str]:
    signtool = which_in("signtool", env)
    if signtool is None:
        raise SystemExit("signtool was not found. Install the Windows SDK signing tools and rerun with --sign.")
    timestamp = os.environ.get("ISPENTIT_SIGN_TIMESTAMP_URL", "http://timestamp.digicert.com")
    command = [signtool, "sign", "/fd", "SHA256", "/tr", timestamp, "/td", "SHA256"]
    thumb = os.environ.get("ISPENTIT_SIGN_THUMBPRINT", "").strip()
    subject = os.environ.get("ISPENTIT_SIGN_SUBJECT", "").strip()
    pfx = os.environ.get("ISPENTIT_SIGN_PFX", "").strip()
    if thumb:
        return command + ["/sha1", thumb]
    if subject:
        return command + ["/n", subject]
    if pfx:
        command += ["/f", pfx]
        password = os.environ.get("ISPENTIT_SIGN_PASSWORD", "")
        if password:
            command += ["/p", password]
        return command
    raise SystemExit(
        "Windows --sign needs ISPENTIT_SIGN_THUMBPRINT, ISPENTIT_SIGN_SUBJECT, or ISPENTIT_SIGN_PFX. "
        "The password stays in ISPENTIT_SIGN_PASSWORD and is not written to the repository."
    )


def sign_file(path: Path, env: dict[str, str]) -> None:
    run([*sign_arguments(env), str(path)], env=env)
    run(["signtool", "verify", "/pa", str(path)], env=env)


def iss_path(path: Path) -> str:
    text = str(path.resolve())
    if '"' in text:
        raise SystemExit(f"the installer script cannot quote this path: {text}")
    return text.replace("\\", "\\\\")


def version_info(version: str) -> str:
    parts = [part for part in version.split(".") if part != ""]
    if not parts or not all(part.isdigit() for part in parts):
        raise SystemExit(f"version {version} cannot be a Windows file version")
    while len(parts) < 4:
        parts.append("0")
    return ".".join(parts[:4])


def find_iscc() -> Path:
    found = shutil.which("ISCC")
    if found:
        return Path(found)
    roots = [
        Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")),
        Path(os.environ.get("ProgramFiles", r"C:\Program Files")),
        Path.home() / "AppData" / "Local" / "Programs",
    ]
    for root in roots:
        candidate = root / "Inno Setup 6" / "ISCC.exe"
        if candidate.is_file():
            return candidate
    raise SystemExit("Inno Setup 6 is required. Install it from https://jrsoftware.org/isdl.php and rerun.")


def compile_installer(stage: Path, dist: Path, version: str, env: dict[str, str], sign: bool) -> Path:
    stem = f"iSpentIt-{version}-windows-x64-setup"
    partial = f"{stem}.partial"
    final = dist / f"{stem}.exe"
    produced = dist / f"{partial}.exe"
    if produced.exists():
        produced.unlink()
    defines = dist / "setup-defines.iss"
    defines.write_text(
        "\n".join([
            f'#define SourceDir "{iss_path(stage)}"',
            f'#define OutputDir "{iss_path(dist)}"',
            f'#define SetupBaseName "{partial}"',
            f'#define AppVersion "{version}"',
            f'#define VersionInfo "{version_info(version)}"',
            f'#define SetupIcon "{iss_path(REPO / "assets" / "images" / "iSpentIt.ico")}"',
            "",
        ]),
        encoding="utf-8",
    )
    wrapper = dist / "compile-setup.iss"
    script = REPO / "packaging" / "windows" / "iSpentIt.iss"
    wrapper.write_text(f'#include "{iss_path(defines)}"\n#include "{iss_path(script)}"\n', encoding="utf-8")
    command = [str(find_iscc()), str(wrapper)]
    if sign:
        def quote_arg(arg: str) -> str:
            if any(ch in arg for ch in ' \t"'):
                return '"' + arg.replace('"', r'\"') + '"'
            return arg
        signature = " ".join(quote_arg(part) for part in sign_arguments(env)) + " $f"
        command.extend(["/DSignSetup=1", "/Sispentit=" + signature])
    try:
        run(command, env=env)
        if not produced.is_file():
            raise SystemExit(f"Inno Setup did not write {produced.name}")
        if sign:
            run(["signtool", "verify", "/pa", str(produced)], env=env)
        produced.replace(final)
    finally:
        defines.unlink(missing_ok=True)
        wrapper.unlink(missing_ok=True)
        if produced.exists():
            produced.unlink()
    return final


def msix_manifest(version: str) -> str:
    # The Store owns the fourth component. Do not coerce an invalid release.
    if (not re.fullmatch(r"[1-9][0-9]{0,4}(?:\.(?:0|[1-9][0-9]{0,4})){2}", version)
            or any(int(n) > 65535 for n in version.split("."))):
        raise SystemExit(f"invalid Microsoft Store version: {version}")
    template = REPO / "packaging" / "windows" / "AppxManifest.xml.in"
    return template.read_text(encoding="utf-8").replace("@VERSION@", version + ".0")


def pack_msix(stage: Path, build: Path, qt: Path, version: str, env: dict[str, str]) -> Path:
    makeappx = which_in("makeappx.exe", env)
    if not makeappx:
        raise SystemExit("MakeAppx.exe is required. Install the Windows SDK and use an x64 developer shell.")
    manifest = msix_manifest(version)
    assets = stage / "Assets"
    assets.mkdir()
    icons = build / "src" / "ui" / "ispentit_msix_icons.exe"
    icon_env = dict(env)
    icon_env["PATH"] = str(qt / "bin") + os.pathsep + env.get("PATH", "")
    run([str(icons), str(REPO / "assets" / "images" / "iSpentIt_light_1024.png"), str(assets)], env=icon_env)
    (stage / "AppxManifest.xml").write_text(manifest, encoding="utf-8")
    dist = stage.parent
    artifact = dist / f"iSpentIt-{version}-windows-x64.msix"
    # Keep the last complete artifact until the SDK finishes validation.
    with tempfile.TemporaryDirectory(dir=dist) as work:
        pending = Path(work) / artifact.name
        run([makeappx, "pack", "/no", "/h", "SHA256", "/d", str(stage), "/p", str(pending)], env=env)
        if not pending.is_file() or not pending.stat().st_size:
            raise SystemExit("MakeAppx did not produce an MSIX")
        with zipfile.ZipFile(pending) as archive:
            # Package part names can be URI-escaped. A literal '+' stays a plus.
            parts = {unquote(name): name for name in archive.namelist()}
            if len(parts) != len(archive.namelist()):
                raise SystemExit("MSIX has duplicate part names")
            for file in stage.rglob("*"):
                name = file.relative_to(stage).as_posix()
                if name == "AppxManifest.xml" or not file.is_file():
                    continue
                if name not in parts or archive.read(parts[name]) != file.read_bytes():
                    raise SystemExit(f"MSIX differs from the verified stage: {name}")
        pending.replace(artifact)
    return artifact


def windows_smoke(stage: Path, *, store: bool) -> None:
    system = os.environ.get("SystemRoot")
    if not system or not os.environ.get("LOCALAPPDATA") or not os.environ.get("USERPROFILE"):
        raise SystemExit("the Windows package check needs SystemRoot, LOCALAPPDATA, and USERPROFILE")
    env = {
        "SystemRoot": system,
        "WINDIR": system,
        "PATH": str(Path(system) / "System32"),
        "TEMP": os.environ.get("TEMP", str(Path(system) / "Temp")),
        "TMP": os.environ.get("TMP", str(Path(system) / "Temp")),
        "USERPROFILE": os.environ["USERPROFILE"],
        "HOMEDRIVE": os.environ.get("HOMEDRIVE", "C:"),
        "HOMEPATH": os.environ.get("HOMEPATH", "\\"),
        "APPDATA": os.environ.get("APPDATA", ""),
        "LOCALAPPDATA": os.environ["LOCALAPPDATA"],
        "USERNAME": os.environ.get("USERNAME", "iSpentIt"),
        "USERDOMAIN": os.environ.get("USERDOMAIN", ""),
        "COMPUTERNAME": os.environ.get("COMPUTERNAME", ""),
        "PATHEXT": ".COM;.EXE;.BAT;.CMD",
        "NUMBER_OF_PROCESSORS": os.environ.get("NUMBER_OF_PROCESSORS", "1"),
        "PROCESSOR_ARCHITECTURE": "AMD64",
        "SystemDrive": os.environ.get("SystemDrive", "C:"),
        "QT_QPA_PLATFORM": "windows",
    }
    log("launching the staged app with development tools hidden")
    created_dir: Path | None = None
    try:
        try:
            result = subprocess.run(
                [str(stage / "iSpentIt.exe"), "--smoke-create"],
                env=env,
                cwd=str(stage),
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                timeout=120,
                check=False,
                errors="replace",
            )
        except subprocess.TimeoutExpired as exc:
            output = exc.stdout or ""
            if isinstance(output, bytes):
                output = output.decode("utf-8", "replace")
            raise SystemExit("clean launch timed out\n" + "\n".join(str(output).splitlines()[-40:])) from exc
        text = result.stdout or ""
        (stage.parent / "smoke-create.log").write_text(text, encoding="utf-8")
        created = [line[8:] for line in text.splitlines() if line.startswith("Created ")]
        if result.returncode != 0 or not created:
            tail = "\n".join(text.splitlines()[-40:])
            raise SystemExit(f"clean launch failed ({result.returncode})\n{tail}")
        path = Path(created[-1].strip())
        created_dir = path.parent
        expected = "GitHub updates OFF" if store else "GitHub updates ON"
        if expected not in text.splitlines():
            raise SystemExit(f"wrong Windows build or missing update policy, expected {expected}")
        consent = "Store consent ON" if store else "Store consent OFF"
        if consent not in text.splitlines():
            raise SystemExit(f"wrong Windows build or missing consent policy, expected {consent}")
        if not path.is_file() or path.stat().st_size <= 0:
            raise SystemExit(f"create reported success but {path} is missing")
        log(f"clean launch created a file ({path.stat().st_size} bytes)")
    finally:
        if created_dir is not None and created_dir.is_dir():
            shutil.rmtree(created_dir, ignore_errors=True)


def package_windows(args: argparse.Namespace) -> None:
    version = read_version()
    env = load_msvc_env()
    qt = windows_qt()
    openssl = windows_openssl()
    pcre2 = windows_pcre2()
    if args.sign:
        sign_arguments(env)
    build = args.build_dir if args.build_dir.is_absolute() else (Path.cwd() / args.build_dir).resolve()
    dist = args.dist if args.dist.is_absolute() else (Path.cwd() / args.dist).resolve()
    dist.mkdir(parents=True, exist_ok=True)
    marker = dist / "INCOMPLETE"
    marker.write_text("Packaging has not completed. Do not distribute this directory.\n", encoding="utf-8")
    if not args.skip_build:
        configure_and_build_windows(build, qt, openssl, pcre2, env, args.cmake_args, store=args.ms_store)
    source = built_windows_exe(build)
    stage = dist / "iSpentIt"
    if stage.exists():
        shutil.rmtree(stage)
    stage.mkdir()
    shutil.copy2(source, stage / "iSpentIt.exe")
    deploy_qt_windows(stage, qt, env)
    deploy_controls_style(stage, build)
    for redist in crt_directories(env):
        license_dir = redist.parent.parent / "License"
        if license_dir.is_dir():
            shutil.copytree(license_dir, stage / "Licenses" / "vc-redist", dirs_exist_ok=True)
    qt_conf = stage / "qt.conf"
    if not qt_conf.is_file():
        qt_conf.write_text("[Paths]\nPrefix=.\n", encoding="utf-8")
    for pattern in ("*.pdb", "*.ilk", "*.exp", "*.lib"):
        for path in stage.rglob(pattern):
            if path.is_file():
                path.unlink()
    runtime = crt_directories(env)
    if runtime:
        log("Visual C++ runtime: " + "; ".join(str(path) for path in runtime))
    else:
        log("Visual C++ redistributable directory was not found. VCToolsRedistDir=" + repr(env.get("VCToolsRedistDir")))
    search = [
        *runtime,
        qt / "bin",
        openssl / "bin",
        openssl / "lib",
        source.parent,
    ]
    bundle_windows_dependencies(stage, search, env)
    assert_release_x64(stage, env)
    notice_inventory.install(stage, "Windows", version)
    if args.sign:
        sign_file(stage / "iSpentIt.exe", env)
    windows_smoke(stage, store=args.ms_store)
    if args.ms_store:
        installer = pack_msix(stage, build, qt, version, env)
    else:
        installer = compile_installer(stage, dist, version, env, args.sign)
    record_sha256(dist, installer)
    marker.unlink()
    log(f"unsigned Store package ready: {installer}" if args.ms_store else f"installer ready: {installer}")
    log(f"staged app: {stage}")


# Host libraries that must match the machine's display and C library.
LINUX_SYSTEM_SONAMES = (
    "libc.so", "libm.so", "libdl.so", "libpthread.so", "librt.so", "libresolv.so",
    "libutil.so", "libnsl.so", "libanl.so", "libstdc++.so", "libgcc_s.so",
    "ld-linux", "libGL.so", "libGLX.so", "libGLdispatch.so", "libOpenGL.so", "libEGL.so",
    "libdrm.so", "libgbm.so", "libX11.so", "libX11-xcb.so", "libXext.so", "libXi.so",
    "libXrender.so", "libXfixes.so", "libXrandr.so", "libXcursor.so", "libXdamage.so",
    "libXcomposite.so", "libXtst.so", "libXau.so", "libXdmcp.so", "libxcb.so", "libxcb-",
    "libxkbcommon.so", "libxkbcommon-x11.so", "libfontconfig.so", "libfreetype.so",
    "libexpat.so", "libpng16.so", "libz.so", "libbz2.so", "libbrotlidec.so",
    "libbrotlicommon.so", "libdbus-1.so", "libudev.so", "libsystemd.so", "libcap.so",
    "libwayland-client.so", "libwayland-cursor.so", "libwayland-egl.so", "libffi.so",
    "libglib-2.0.so", "libgobject-2.0.so", "libgio-2.0.so", "libgthread-2.0.so",
    "libgtk-3.so", "libgdk-3.so", "libgdk_pixbuf", "libpango", "libcairo.so",
    "libatk-1.0.so", "libatk-bridge", "libatspi.so", "libharfbuzz.so",
    "libselinux.so", "libmount.so", "libblkid.so", "libpcre.so",
)
LINUX_PLUGIN_DIRS = (
    "imageformats", "tls", "xcbglintegrations", "wayland-decoration-client",
    "wayland-graphics-integration-client", "wayland-shell-integration",
    "platforminputcontexts", "platformthemes", "iconengines", "networkinformation",
)
LINUX_PLUGIN_FILES = (
    "platforms/libqxcb.so",
    "platforms/libqwayland-egl.so",
    "platforms/libqwayland-generic.so",
    "platforms/libqoffscreen.so",
    "platforms/libqminimal.so",
)


def linux_qt() -> Path:
    candidates: list[Path] = []
    for variable in ("CMAKE_PREFIX_PATH", "Qt6_DIR"):
        raw = os.environ.get(variable)
        if not raw:
            continue
        candidates.extend(Path(part) for part in raw.split(os.pathsep) if part)
    arch = "gcc_arm64" if platform.machine().lower() in {"aarch64", "arm64"} else "gcc_64"
    candidates.append(Path.home() / ".local" / "ispentit-deps" / "qt" / "6.8.3" / arch)
    seen: list[Path] = []
    for path in candidates:
        if (path / "libexec" / "qmlimportscanner").is_file() or (path / "bin" / "qmlimportscanner").is_file():
            return path
        if path.name == "Qt6" and len(path.parents) > 2:
            prefix = path.parents[2]
            if (prefix / "libexec" / "qmlimportscanner").is_file():
                return prefix
        seen.append(path)
    raise SystemExit(
        "Qt 6.8 for Linux was not found. Set CMAKE_PREFIX_PATH to the Qt prefix.\n"
        + "\n".join(str(path) for path in seen)
    )


def linux_pcre2() -> Path:
    candidates: list[Path] = []
    if os.environ.get("ISPENTIT_PCRE2_ROOT"):
        candidates.append(Path(os.environ["ISPENTIT_PCRE2_ROOT"]))
    candidates.append(Path.home() / ".local" / "ispentit-deps" / "pcre2-10.49")
    for path in candidates:
        if (path / "lib" / "pkgconfig" / "libpcre2-8.pc").is_file() or (path / "include" / "pcre2.h").is_file():
            return path
    raise SystemExit(
        "PCRE2 10.49 was not found. Set ISPENTIT_PCRE2_ROOT to the prefix that contains lib/pkgconfig/libpcre2-8.pc."
    )


def find_patchelf() -> Path:
    found = shutil.which("patchelf")
    if found:
        return Path(found)
    local = Path.home() / ".local" / "bin" / "patchelf"
    if local.is_file():
        return local
    raise SystemExit("patchelf is required to package on Linux. Install it and rerun.")


def require_linux_cache(build: Path) -> None:
    cache = build / "CMakeCache.txt"
    if not cache.is_file():
        return
    text = cache.read_text(encoding="utf-8", errors="replace")
    match = re.search(r"^CMAKE_SYSTEM_NAME:INTERNAL=(.*)$", text, re.MULTILINE)
    if match and match.group(1) != "Linux":
        raise SystemExit(
            f"{build} is a {match.group(1)} build. "
            "Pass --build-dir with a new directory for the Linux package."
        )


def configure_and_build_linux(build: Path, qt: Path, pcre2: Path, extra: list[str]) -> None:
    if not (SQLCIPHER_SOURCE / "sqlite3.c").is_file():
        raise SystemExit("SQLCipher source is missing. From the repository root, run the prepare step in doc/building.md.")
    for tool in ("cmake", "ninja", "pkg-config"):
        if shutil.which(tool) is None:
            raise SystemExit(f"{tool} is required to package on Linux.")
    require_linux_cache(build)
    output = build / "app"
    pkg_config = str(pcre2 / "lib" / "pkgconfig")
    env = dict(os.environ)
    env["PKG_CONFIG_PATH"] = pkg_config + (os.pathsep + env["PKG_CONFIG_PATH"] if env.get("PKG_CONFIG_PATH") else "")
    env["LD_LIBRARY_PATH"] = os.pathsep.join([
        str(qt / "lib"),
        str(pcre2 / "lib"),
        env.get("LD_LIBRARY_PATH", ""),
    ]).strip(os.pathsep)
    cmake = [
        "cmake", "-S", str(REPO), "-B", str(build), "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DISPENTIT_PACKAGE_NOTICES=ON",
        f"-DCMAKE_PREFIX_PATH={qt}",
        "-DCMAKE_SKIP_RPATH=ON",
        "-DISPENTIT_STORAGE_PROTOTYPE=ON",
        "-DISPENTIT_IMPORT_WORKFLOW=ON",
        "-DISPENTIT_IMPORT_UI=ON",
        "-DISPENTIT_RULES=ON",
        "-DISPENTIT_UPDATES=ON",
        "-DISPENTIT_DIAGNOSTICS=OFF",
        f"-DISPENTIT_SQLCIPHER_SOURCE={SQLCIPHER_SOURCE}",
        f"-DISPENTIT_APPLICATION_OUTPUT_DIRECTORY={output}",
        *extra,
    ]
    run(cmake, env=env)
    cache = (build / "CMakeCache.txt").read_text(encoding="utf-8", errors="replace")
    if "ISPENTIT_DIAGNOSTICS:BOOL=ON" in cache:
        raise SystemExit("refusing to package a diagnostics build")
    if "ISPENTIT_RULES:BOOL=ON" not in cache:
        raise SystemExit("refusing to package without rules")
    if "ISPENTIT_UPDATES:BOOL=ON" not in cache:
        raise SystemExit("refusing to package without update checks")
    jobs = str(max(1, min(os.cpu_count() or 2, 8)))
    run(["cmake", "--build", str(build), "--target", "ispentit_import_experiment", "--target", "ispentit_controls_styleplugin", "--parallel", jobs], env=env)


def built_linux_exe(build: Path) -> Path:
    output = build / "app"
    for candidate in (output / "iSpentIt", output / "Release" / "iSpentIt"):
        if candidate.is_file():
            return candidate
    raise SystemExit("the package build did not produce app/iSpentIt")


def is_elf(path: Path) -> bool:
    try:
        return path.is_file() and not path.is_symlink() and path.read_bytes()[:4] == b"\x7fELF"
    except OSError:
        return False


def linux_system_path(path: Path) -> bool:
    text = str(path.resolve())
    return text.startswith(("/lib/", "/lib64/", "/usr/lib/", "/usr/lib64/"))


def linux_system_soname(name: str) -> bool:
    return name.startswith(LINUX_SYSTEM_SONAMES)


def ldd_entries(path: Path, env: dict[str, str]) -> list[tuple[str, Path | None]]:
    result = subprocess.run(
        ["ldd", str(path)], text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        env=env, errors="replace", check=False,
    )
    if result.returncode != 0:
        raise SystemExit(f"ldd failed for {path}\n{result.stdout}")
    found: list[tuple[str, Path | None]] = []
    for raw in result.stdout.splitlines():
        line = raw.strip()
        if "=>" not in line:
            continue
        name, rest = line.split("=>", 1)
        name = name.strip()
        rest = rest.strip()
        if rest.startswith("not found"):
            found.append((name, None))
            continue
        resolved = rest.split(" (", 1)[0].strip()
        if resolved:
            found.append((name, Path(resolved)))
    return found


def should_bundle_linux(name: str, resolved: Path) -> bool:
    if linux_system_soname(name) and linux_system_path(resolved):
        return False
    if name.startswith(("libQt6", "libicu", "libpcre2", "libcrypto", "libssl")):
        return True
    return not linux_system_path(resolved)


def bundle_linux_dependencies(stage: Path, binary: Path, search_env: dict[str, str]) -> None:
    lib_dir = stage / "lib"
    lib_dir.mkdir(parents=True, exist_ok=True)
    pending = [binary]
    seen: set[Path] = set()
    copied: list[str] = []
    missing: list[str] = []
    while pending:
        current = pending.pop()
        resolved_current = current.resolve()
        if resolved_current in seen or not is_elf(current):
            continue
        seen.add(resolved_current)
        for name, resolved in ldd_entries(current, search_env):
            if resolved is None:
                missing.append(f"{current.name} -> {name}")
                continue
            if not should_bundle_linux(name, resolved):
                continue
            dest = lib_dir / resolved.name
            if not dest.exists():
                shutil.copy2(resolved, dest)
                copied.append(dest.name)
            pending.append(dest)
    if missing:
        raise SystemExit("missing Linux libraries:\n" + "\n".join(sorted(set(missing))))
    if copied:
        log("bundled " + ", ".join(sorted(set(copied))))


def origin_rpath(path: Path, lib_dir: Path) -> str:
    relative = os.path.relpath(lib_dir, path.parent)
    if relative == ".":
        return "$ORIGIN"
    return "$ORIGIN/" + relative.replace(os.sep, "/")


def patch_linux_rpath(stage: Path) -> None:
    patchelf = find_patchelf()
    lib_dir = stage / "lib"
    for path in [stage / "iSpentIt.bin", *stage.rglob("*")]:
        if not is_elf(path):
            continue
        run([str(patchelf), "--set-rpath", origin_rpath(path, lib_dir), str(path)])


def assert_linux_closure(stage: Path) -> None:
    binary = stage / "iSpentIt.bin"
    text = subprocess.check_output(["readelf", "-h", str(binary)], text=True, errors="replace")
    machine = platform.machine().lower()
    if machine in {"x86_64", "amd64"} and "X86-64" not in text:
        raise SystemExit("iSpentIt.bin is not an x64 build. This installer matches the build machine.")
    if machine in {"aarch64", "arm64"} and "AArch64" not in text:
        raise SystemExit("iSpentIt.bin is not an arm64 build. This installer matches the build machine.")
    needed = subprocess.check_output(["readelf", "-d", str(binary)], text=True, errors="replace")
    if "Qt6Cored" in needed or "Qt6Guid" in needed:
        raise SystemExit("refusing to package a debug build")
    if "libQt6Core.so" not in needed:
        raise SystemExit("iSpentIt.bin does not import Qt. Deployment did not see the release program.")
    env = dict(os.environ)
    env["LD_LIBRARY_PATH"] = str(stage / "lib")
    outside: list[str] = []
    for path in [binary, *stage.rglob("*.so")]:
        if not is_elf(path):
            continue
        for name, resolved in ldd_entries(path, env):
            if resolved is None:
                outside.append(f"{path.name} -> {name} not found")
                continue
            if should_bundle_linux(name, resolved) and stage not in resolved.resolve().parents and resolved.resolve() != (stage / "lib" / resolved.name).resolve():
                if not str(resolved.resolve()).startswith(str((stage / "lib").resolve())):
                    outside.append(f"{path.name} -> {name} at {resolved}")
    if outside:
        raise SystemExit("libraries still point outside the package:\n" + "\n".join(sorted(set(outside))))


def copy_qml_tree(source: Path, dest: Path) -> None:
    def ignored(_directory: str, names: list[str]) -> list[str]:
        skip = set()
        for name in names:
            if name.endswith((".prl", ".debug", ".a", ".o")) or name.startswith("objects-"):
                skip.add(name)
        return sorted(skip)
    shutil.copytree(source, dest, dirs_exist_ok=True, symlinks=False, ignore=ignored)


def deploy_linux_qt(stage: Path, qt: Path, build: Path) -> None:
    plugins = qt / "plugins"
    for relative in LINUX_PLUGIN_FILES:
        source = plugins / relative
        if not source.is_file():
            continue
        dest = stage / "plugins" / relative
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, dest)
    for relative in LINUX_PLUGIN_DIRS:
        source = plugins / relative
        if source.is_dir():
            copy_qml_tree(source, stage / "plugins" / relative)
    if not (stage / "plugins" / "platforms" / "libqxcb.so").is_file():
        raise SystemExit("the X11 platform plugin was not copied into the app")
    if not (stage / "plugins" / "platforms" / "libqoffscreen.so").is_file():
        raise SystemExit("the offscreen platform plugin was not copied into the app")
    scanner = qt / "libexec" / "qmlimportscanner"
    if not scanner.is_file():
        scanner = qt / "bin" / "qmlimportscanner"
    if not scanner.is_file():
        raise SystemExit("qmlimportscanner was not found in the Qt prefix")
    result = subprocess.run(
        [str(scanner), "-rootPath", str(REPO / "src" / "ui"), "-importPath", str(qt / "qml")],
        text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, errors="replace", check=False,
    )
    if result.returncode != 0:
        raise SystemExit(f"qmlimportscanner failed\n{(result.stdout or '')[-2000:]}")
    try:
        modules = json.loads(result.stdout)
    except json.JSONDecodeError as exc:
        raise SystemExit("qmlimportscanner did not return JSON") from exc
    qml_root = (qt / "qml").resolve()
    for module in modules:
        if not isinstance(module, dict):
            continue
        raw = module.get("path")
        if not isinstance(raw, str) or not raw:
            continue
        source = Path(raw)
        if not source.is_dir():
            continue
        try:
            relative = source.resolve().relative_to(qml_root)
        except ValueError:
            continue
        copy_qml_tree(source, stage / "qml" / relative)
    module = build / "src" / "ui" / "controls" / "iSpentItControls"
    if not module.is_dir():
        raise SystemExit("the iSpentItControls module was not built")
    copy_qml_tree(module, stage / "qml" / "iSpentItControls")
    if not (stage / "qml" / "iSpentItControls" / "qmldir").is_file():
        raise SystemExit("iSpentItControls qmldir was not staged")
    (stage / "qt.conf").write_text(
        "[Paths]\nPrefix=.\nPlugins=plugins\nImports=qml\nQml2Imports=qml\n",
        encoding="utf-8",
    )


def install_linux_launcher(stage: Path) -> None:
    for size in (16, 32, 64, 128, 256, 512, 1024):
        source = REPO / "assets" / "images" / f"iSpentIt_light_{size}.png"
        if not source.is_file():
            raise SystemExit(f"missing icon {source.name}")
        dest = stage / "share" / "icons" / "hicolor" / f"{size}x{size}" / "apps"
        dest.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, dest / "iSpentIt.png")
    launcher = stage / "iSpentIt"
    launcher.write_text(
        "#!/bin/sh\n"
        "set -eu\n"
        "HERE=$(CDPATH= cd -- \"$(dirname -- \"$0\")\" && pwd)\n"
        "unset QT_PLUGIN_PATH QML_IMPORT_PATH QML2_IMPORT_PATH QT_QPA_PLATFORM_PLUGIN_PATH\n"
        "export LD_LIBRARY_PATH=\"$HERE/lib\"\n"
        "export QT_PLUGIN_PATH=\"$HERE/plugins\"\n"
        "export QML2_IMPORT_PATH=\"$HERE/qml\"\n"
        "export QT_QPA_PLATFORM_PLUGIN_PATH=\"$HERE/plugins/platforms\"\n"
        "exec \"$HERE/iSpentIt.bin\" \"$@\"\n",
        encoding="utf-8",
    )
    launcher.chmod(launcher.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)


def linux_runtime_env(home: Path, display: bool) -> dict[str, str]:
    runtime = home / "runtime"
    runtime.mkdir(mode=0o700, exist_ok=True)
    env = {
        "HOME": str(home),
        "PATH": "/usr/bin:/bin",
        "USER": os.environ.get("USER", "ispentit"),
        "LOGNAME": os.environ.get("USER", "ispentit"),
        "LANG": os.environ.get("LANG", "C.UTF-8"),
        "TMPDIR": str(home / "tmp"),
        "XDG_RUNTIME_DIR": str(runtime),
        "XDG_DATA_HOME": str(home / ".local" / "share"),
        "XDG_CONFIG_HOME": str(home / ".config"),
        "XDG_CACHE_HOME": str(home / ".cache"),
    }
    if display and os.environ.get("DISPLAY"):
        env["DISPLAY"] = os.environ["DISPLAY"]
        if os.environ.get("XAUTHORITY"):
            env["XAUTHORITY"] = os.environ["XAUTHORITY"]
    if display and os.environ.get("WAYLAND_DISPLAY"):
        env["WAYLAND_DISPLAY"] = os.environ["WAYLAND_DISPLAY"]
        if os.environ.get("XDG_RUNTIME_DIR"):
            env["XDG_RUNTIME_DIR"] = os.environ["XDG_RUNTIME_DIR"]
    if not display:
        env["QT_QPA_PLATFORM"] = "offscreen"
    return env


def linux_smoke(executable: Path, home: Path) -> None:
    display = bool(os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY"))
    home.mkdir(parents=True, exist_ok=True)
    (home / "tmp").mkdir(parents=True, exist_ok=True)
    env = linux_runtime_env(home, display)
    log(f"launching {executable} with development libraries hidden")
    created_dir: Path | None = None
    try:
        try:
            result = subprocess.run(
                [str(executable), "--smoke-create"],
                env=env, cwd=str(home), text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                timeout=120, check=False, errors="replace",
            )
        except subprocess.TimeoutExpired as exc:
            output = exc.stdout or ""
            if isinstance(output, bytes):
                output = output.decode("utf-8", "replace")
            raise SystemExit("clean launch timed out\n" + "\n".join(str(output).splitlines()[-40:])) from exc
        text = result.stdout or ""
        created = [line[8:] for line in text.splitlines() if line.startswith("Created ")]
        if result.returncode != 0 or not created:
            tail = "\n".join(text.splitlines()[-40:])
            raise SystemExit(f"clean launch failed ({result.returncode})\n{tail}")
        path = Path(created[-1].strip())
        created_dir = path.parent
        if not path.is_file() or path.stat().st_size <= 0:
            raise SystemExit(f"create reported success but {path} is missing")
        log(f"clean launch created a file ({path.stat().st_size} bytes)")
    finally:
        if created_dir is not None and created_dir.is_dir():
            shutil.rmtree(created_dir, ignore_errors=True)


def write_linux_installer(stage: Path, dest: Path) -> None:
    template = (REPO / "packaging" / "linux" / "install.sh").read_text(encoding="utf-8")
    placeholder = "@PAYLOAD_OFFSET@"
    if template.count(placeholder) != 1:
        raise SystemExit("packaging/linux/install.sh must contain @PAYLOAD_OFFSET@ once")
    prefix, suffix = template.split(placeholder, 1)
    if not suffix.startswith("\n") and "\r" in template:
        raise SystemExit("packaging/linux/install.sh must use LF line endings")
    offset = len(prefix.encode("utf-8")) + 12 + len(suffix.encode("utf-8"))
    header = prefix + f"{offset:012d}" + suffix
    if not header.endswith("\n"):
        header += "\n"
        offset += 1
        header = prefix + f"{offset:012d}" + suffix
        if not header.endswith("\n"):
            header += "\n"
    encoded = header.encode("utf-8")
    if len(encoded) != offset:
        raise SystemExit(f"installer header is {len(encoded)} bytes, payload offset is {offset}")
    with tempfile.TemporaryDirectory() as raw:
        payload_dir = Path(raw)
        archive_root = payload_dir / "iSpentIt"
        shutil.copytree(stage, archive_root, symlinks=False)
        archive = payload_dir / "payload.tar.gz"
        subprocess.check_call(["tar", "-C", str(payload_dir), "-czf", str(archive), "iSpentIt"])
        dest.write_bytes(encoded + archive.read_bytes())
    dest.chmod(dest.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)


def verify_linux_installer(installer: Path) -> None:
    home = Path(tempfile.mkdtemp(prefix="ispentit-install-"))
    try:
        (home / "Documents").mkdir(parents=True)
        kept = home / "Documents" / "Household.ispentit"
        kept.write_bytes(b"keep")
        env = {
            "HOME": str(home),
            "PATH": "/usr/bin:/bin",
            "USER": os.environ.get("USER", "ispentit"),
            "TMPDIR": str(home),
            "LANG": "C.UTF-8",
        }
        result = subprocess.run(
            ["sh", str(installer), "--no-launch"],
            env=env, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            check=False, errors="replace",
        )
        if result.returncode != 0 or "iSpentIt is installed." not in (result.stdout or ""):
            raise SystemExit(f"installer failed ({result.returncode})\n{result.stdout}")
        prefix = home / ".local" / "opt" / "iSpentIt"
        desktop = (home / ".local" / "share" / "applications" / "iSpentIt.desktop").read_text(encoding="utf-8")
        mime = (home / ".local" / "share" / "mime" / "packages" / "ispentit.xml").read_text(encoding="utf-8")
        if f"Exec={prefix}/iSpentIt %f" not in desktop or "*.ispentit" not in mime:
            raise SystemExit("the installer did not register .ispentit")
        if not (prefix / "iSpentIt").is_file() or not os.access(prefix / "iSpentIt", os.X_OK):
            raise SystemExit("the installed launcher is not executable")
        notice_inventory.verify(prefix, "Linux", read_version())
        linux_smoke(prefix / "iSpentIt", home / "smoke-home")
        remove = subprocess.run(
            ["sh", str(prefix / "uninstall")],
            env=env, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            check=False, errors="replace",
        )
        if remove.returncode != 0 or prefix.exists() or not kept.is_file() or kept.read_bytes() != b"keep":
            raise SystemExit(f"uninstall failed ({remove.returncode})\n{remove.stdout}")
        log("installer installed, opened a file, and uninstalled without removing a saved file")
    finally:
        shutil.rmtree(home, ignore_errors=True)


def package_linux(args: argparse.Namespace) -> None:
    if args.sign:
        raise SystemExit("Linux packaging does not sign. Run without --sign.")
    version = read_version()
    qt = linux_qt()
    pcre2 = linux_pcre2()
    build = args.build_dir if args.build_dir.is_absolute() else (Path.cwd() / args.build_dir).resolve()
    dist = args.dist if args.dist.is_absolute() else (Path.cwd() / args.dist).resolve()
    dist.mkdir(parents=True, exist_ok=True)
    marker = dist / "INCOMPLETE"
    marker.write_text("Packaging has not completed. Do not distribute this directory.\n", encoding="utf-8")
    if not args.skip_build:
        configure_and_build_linux(build, qt, pcre2, args.cmake_args)
    source = built_linux_exe(build)
    stage = dist / "linux-app"
    if stage.exists():
        shutil.rmtree(stage)
    stage.mkdir()
    binary = stage / "iSpentIt.bin"
    shutil.copy2(source, binary)
    binary.chmod(binary.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    search_env = dict(os.environ)
    search_env["LD_LIBRARY_PATH"] = os.pathsep.join([
        str(qt / "lib"),
        str(pcre2 / "lib"),
        str(stage / "lib"),
    ])
    bundle_linux_dependencies(stage, binary, search_env)
    deploy_linux_qt(stage, qt, build)
    style = build / "src" / "ui" / "controls" / "libispentit_controls_style.so"
    if not style.is_file():
        raise SystemExit("libispentit_controls_style.so was not built")
    shutil.copy2(style, stage / "lib" / style.name)
    # Plugins and QML modules import more libraries than the program itself.
    extra = [path for path in stage.rglob("*") if is_elf(path)]
    for path in extra:
        bundle_linux_dependencies(stage, path, search_env)
    install_linux_launcher(stage)
    patch_linux_rpath(stage)
    assert_linux_closure(stage)
    notice_inventory.install(stage, "Linux", version)
    home = Path(tempfile.mkdtemp(prefix="ispentit-smoke-"))
    try:
        linux_smoke(stage / "iSpentIt", home)
    finally:
        shutil.rmtree(home, ignore_errors=True)
    installer = dist / f"iSpentIt-{version}-{os_tag()}-setup.run"
    write_linux_installer(stage, installer)
    verify_linux_installer(installer)
    record_sha256(dist, installer)
    marker.unlink()
    log(f"installer ready: {installer}")
    log(f"staged app: {stage}")


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Package iSpentIt for distribution.")
    parser.add_argument("--build-dir", type=Path, default=REPO / "build-package")
    parser.add_argument("--dist", type=Path, default=REPO / "dist")
    parser.add_argument("--skip-build", action="store_true")
    parser.add_argument("--ms-store", action="store_true",
                        help="Windows: build an unsigned MSIX for Partner Center in separate ms-store subdirectories.")
    parser.add_argument("--sign", action="store_true", help="macOS: Developer ID, DMG, and notarize when credentials are set. Windows: Authenticode-sign the app and the installer.")
    parser.add_argument("--identity", help="macOS codesign identity")
    parser.add_argument("--smoke", action="store_true", help="macOS: launch the packaged app with Homebrew hidden and create a file. Windows and Linux always do this check.")
    parser.add_argument("--cmake-args", action="append", default=[], help="extra cmake configure argument. Repeat for each one")
    args = parser.parse_args(argv)
    if args.ms_store:
        if platform.system() != "Windows":
            parser.error("--ms-store requires Windows and the Windows SDK")
        if args.sign or args.identity is not None or args.skip_build:
            parser.error("--ms-store cannot be combined with --sign, --identity or --skip-build")
        args.build_dir /= "ms-store"
        args.dist /= "ms-store"
    return args


def main(argv: list[str]) -> int:
    system = platform.system()
    if system == "Linux":
        package_linux(parse_args(argv))
        return 0
    if system == "Windows":
        package_windows(parse_args(argv))
        return 0
    if system != "Darwin":
        raise SystemExit(f"unsupported operating system {system}")
    package_macos(parse_args(argv))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except subprocess.CalledProcessError as exc:
        command = exc.cmd if isinstance(exc.cmd, str) else shown_command(list(exc.cmd))
        log(f"command failed ({exc.returncode}): {command}")
        sys.exit(exc.returncode or 1)
