# Local application packages

The light artwork is the fixed installed icon. Welcome and running icons follow the system appearance and fall back to light. Installed Finder, Explorer, and launcher icons stay on the light artwork. Supplied PNG sizes keep transparent outer corners. See [asset maintenance](../assets/images/README.md). This does not restyle the rest of the UI.

These local packages are for development on the build machine. A downloadable macOS app is a separate command, below. iSpentIt is under the Unlicense. Dependency notices travel inside the app. See [LICENSE](../LICENSE). Publication still needs an explicit approval.

## Distribution

Follow [Releasing iSpentIt](../doc/releasing.md) for the tag, native builds,
combined checksums, owner approval and GitHub publication.

From the repository root:

```sh
python3 tools/package.py
APPLE_NOTARY_PROFILE=machines-notary python3 tools/package.py --sign --smoke
```

`python3 tools/package.py` builds a rules-enabled Release app in `build-package/` and writes `dist/iSpentIt.app` plus a zip. It does not replace `./build/iSpentIt`. Diagnostics stay off. The packaged app can check GitHub for a newer release. See [update checks](../doc/updates.md).

Each successful package command updates `SHA256SUMS` in its output directory.
It keeps entries for other filenames, including older versions. Assemble a
fresh manifest for just the three current installers before uploading. An
older iSpentIt refuses an update whose checksum is missing or different.

`--sign` signs with the Developer ID Application certificate in the keychain, using the hardened runtime. It writes a DMG with an `/Applications` shortcut. `machines-notary` is the keychain label from `notarytool store-credentials`. It is not the password. The password stays in the login keychain. When that profile, or the other notary variables accepted by `tools/package.py`, is set, the script notarizes the app and the DMG and staples both. It does not upload the DMG anywhere else.

`--smoke` launches that packaged app with Homebrew hidden and creates a file through the same command as Create file. The file is temporary and is removed at the end of the check.

Run the macOS packaged smoke test with access to the logged-in macOS desktop from the first launch. When running from Codex, request desktop access before invoking `--smoke`. The sandboxed launch can abort during Cocoa initialization and trigger a macOS crash alert.

iSpentIt uses the shared QIF, QFX, and OFX content type identifiers so Finder can list it alongside other finance apps. Verify changes to these declarations with Launch Services on a Mac that has another handler installed. Check that the rebuilt bundle appears among the apps that can open synthetic statement files.

The bundle id is `com.stefanwessels.iSpentIt`. Settings use iSpentIt for both the organization and application name. Earlier settings and saved credentials do not carry over. The app registers `.ispentit`. Opening that file in Finder starts iSpentIt and opens it. A password-protected file stays on the welcome screen with that file selected and asks for the password. If iSpentIt already has a file open, the window comes forward and that file stays open. The script copies Qt, its plugins, QML, and every non-system library those binaries link, then refuses to finish if any of them still points outside the app or requires a newer system than macOS 14.4. Qt 6.12's own floor is 14.4, and it is built with the current SDK by `python3 tools/build_macos_14_4.py`. That build does not replace the Homebrew Qt used by `./build/iSpentIt`.

All three packages also declare support for existing `.spentit` documents.
Choose **Browse…** in iSpentIt if the OS still selects the old application.

## Windows installer

Both Windows channels embed [PerMonitorV2](windows/iSpentIt.manifest) in
`iSpentIt.exe`. The packager uses the Windows SDK's `mt.exe` to check the
linked executable for that declaration and the existing `asInvoker` and
`uiAccess="false"` settings before signing or packaging. The separate
[MSIX manifest](windows/AppxManifest.xml.in) supplies the Store identity.

On Windows the same command writes `dist/iSpentIt-<version>-windows-x64-setup.exe`. Run it from the Visual Studio developer environment in [Windows development setup](../doc/windows-development-setup.md), or from any prompt: the script loads the x64 MSVC environment itself and prefers toolset 14.44 when that toolset is installed. It configures `build-package/` and leaves `./build/iSpentIt` alone. The download is the setup program. `dist/iSpentIt/` is the staged app the installer packs.

The setup program installs for the current user, under `%LOCALAPPDATA%\Programs\iSpentIt`, without an administrator password. A silent update opens iSpentIt when the setup finishes. The wizard still asks before opening it. It adds a Start menu entry and a desktop icon, both named iSpentIt. It registers `.ispentit` so opening a file from File Explorer starts iSpentIt and opens that file. A password-protected file still asks for the password. Install, upgrade, and uninstall do not change files in Documents or the remembered-file setting. The installer refuses Windows older than Windows 10 version 1809, which is Qt 6.8's published floor. That is not a promise that 1809 has been tested.

The staged program contains the Qt libraries, plugins, and QML, every non-Windows library the program imports, and the Visual C++ runtime DLLs beside `iSpentIt.exe`. The Visual C++ redistributable installer is not shipped. Third-party notices are in the `Licenses` folder. The script refuses to finish unless `iSpentIt.exe` is x64, imports release Qt, contains `qwindows.dll`, and can create a temporary file when `PATH` contains only `System32`. That launch uses the real Windows profile for the empty session-lock directory. The temporary file is removed afterward.

Qt, OpenSSL, and PCRE2 are found from `CMAKE_PREFIX_PATH`, `OPENSSL_ROOT_DIR`, and `ISPENTIT_PCRE2_ROOT`. When those are unset, the script uses the prefixes in the Windows setup document. Pass extra CMake arguments with repeated `--cmake-args`.

`--sign` Authenticode-signs `iSpentIt.exe`, the setup program, and the uninstaller. Set one of `ISPENTIT_SIGN_THUMBPRINT`, `ISPENTIT_SIGN_SUBJECT`, or `ISPENTIT_SIGN_PFX`. A PFX password stays in `ISPENTIT_SIGN_PASSWORD`. The signature is timestamped with `ISPENTIT_SIGN_TIMESTAMP_URL`, or `http://timestamp.digicert.com` when that is unset. The script does not store the password. A new signed file can still show SmartScreen until Windows has seen that file widely. After More info, the verified publisher name is the certificate subject.

## Microsoft Store MSIX

On Windows, `python tools/package.py --ms-store` builds a separate x64 MSIX
for Partner Center. It uses the Windows SDK's MakeAppx instead of Inno Setup,
compiles out GitHub updates and keeps its build, staging and checksums in
`ms-store/` under the chosen build and distribution directories.
See [Microsoft Store distribution](../doc/microsoft-store.md) for the
reserved identity, checks and submission procedure.

## Linux installer

On Linux the same command writes `dist/iSpentIt-<version>-linux-<arch>-setup.run`. It configures `build-package/` unless that directory is already a build for another system. Pass `--build-dir` for a second directory. It leaves `./build/iSpentIt` alone. The download is the setup program. `dist/linux-app/` is the staged app the installer packs.

Run it with `sh iSpentIt-<version>-linux-<arch>-setup.run`. A downloaded file is not marked executable, so `sh` is the command that works without changing that. An update from inside iSpentIt uses the same command with `--no-launch`, then opens the installed app. The setup program installs for the current user, under `~/.local/opt/iSpentIt`, without an administrator password. It adds an application menu entry named iSpentIt and registers `.ispentit`, so opening a file starts iSpentIt and opens that file. A password-protected file still asks for the password. Install, upgrade, and uninstall do not change files saved in Documents or the remembered-file setting. Lock files stay in [the shared lock directory](../doc/document-locking.md), so the program files are not installed there.

The staged program contains the Qt libraries, plugins, and QML, and every library the program imports that is not part of the system C library or the machine's graphics libraries. Third-party notices are in the `Licenses` folder. The script refuses to finish unless the program imports release Qt, the archive can be installed into an empty home, that copy can create a temporary file with development libraries hidden, and uninstall leaves a saved file in place. The graphics libraries and glibc stay on the machine that runs the package command. Another distribution is not promised until it has been launched there.

Qt and PCRE2 are found from `CMAKE_PREFIX_PATH` and `ISPENTIT_PCRE2_ROOT`. When those are unset, the script uses the prefixes in the Linux setup document. OpenSSL is the copy the program links. Pass extra CMake arguments with repeated `--cmake-args`. `--sign` is refused. Linux packages are not signed by this command.

`patchelf` has to be on `PATH`. The local `package_local.py` tree is still not a self-contained download.

## macOS local packages

Keep using `./build/iSpentIt` for the normal development executable. That executable accepts one `.ispentit` path on the command line, or one `.qif`, `.ofx`, `.qfx`, `.qbo`, or `.aso` path. A statement path imports after the remembered file opens. The plain executable is not a Finder document handler. The separate `ispentit_macos_bundle` target produces `local-app/iSpentIt.app` inside the configured build directory, with the supplied light ICNS, a local bundle identifier, the owned `.ispentit` document type, and alternate handlers for those statement extensions. Finder binds `.ispentit` to one app. Statement files appear in Open With. Local and packaged builds share iSpentIt settings.

To create a fresh package from the repository root, with a Release build configured (choose an unused output name):

```sh
python3 tools/package_local.py --build build/import-ui-rules-release \
  --output build/packages/macos-next --qt-deploy /opt/homebrew/bin/macdeployqt
open build/packages/macos-next/iSpentIt.app
```

`--qt-deploy` is optional when the matching Qt tool is on PATH; the path shown is only an example. For split Qt installations, add `--libpath /path/to/extra/frameworks` as needed; the deployment tool’s adjacent `lib` directory is searched automatically. Deployment output is saved to `deployment.log`, and reported errors fail packaging even if Qt returns success. The script builds the bundle, copies it to a new directory, runs Qt's deployment tool with the QML source directory, and applies ad-hoc signing. Local packages retain binary symbols (`-no-strip`); the bundle explicitly links QtSvg so split Qt installations expose its framework during deployment. It also creates a `.tar.gz` archive. Ad-hoc signing is not notarization or a distribution signature. A build-tree bundle still uses development dependencies; use the deployed copy for local package testing.

## Linux local packages

First configure a native Release application build using the [application dependency instructions](../doc/building.md#application), with storage/import/UI/rules enabled and matching native dependencies. Then:

```sh
python3 tools/package_local.py --build build/linux-release --output build/packages/linux-local
build/packages/linux-local/bin/iSpentIt
```

This stages `bin/iSpentIt`, a `.desktop` entry and hicolor PNG icons at all supplied sizes, then creates a `.tar.gz`. It requires installed compatible Qt/QML/platform plugins, OpenSSL and PCRE2. It is a host-local install tree, not the downloadable installer. Use `python3 tools/package.py` for that. For desktop integration of this local tree, install into a prefix whose `bin` is on PATH and whose `share` is in the desktop's data search path, for example:

```sh
cmake --install build/linux-release --component iSpentIt --prefix "$HOME/.local"
```

The package script itself does not install into the user's home or change desktop settings.

## Windows (packaging not yet run)

A native rules-enabled Release build is described in [Windows development setup](../doc/windows-development-setup.md). The package command below has not been run, and `windeployqt` has not been executed.

The executable target has a Windows icon resource, using `assets/images/iSpentIt.ico` generated losslessly from the supplied light PNG sizes 16–256. Regenerate it with `python3 tools/generate_windows_icon.py`; Python is not required for normal application builds. Both PNG variants remain embedded for runtime theme changes.

When a package is requested:

```powershell
python tools/package_local.py --build build/windows-release --output build/packages/windows-local --exe build/windows-release/Release/iSpentIt.exe --qt-deploy C:/Qt/6.8.3/msvc2022_64/bin/windeployqt.exe --dll C:/dependencies/bin/libcrypto-3-x64.dll --dll C:/dependencies/bin/pcre2-8.dll
```

Paths and DLL names are examples; use the matching compiler/Qt/dependency installation and actual executable location. Repeat `--dll` for every required non-Qt runtime DLL. The script builds the application, stages the executable and supplied DLLs, runs `windeployqt` including QML dependencies, and creates a ZIP. Dependency completeness and execution of that ZIP remain unverified. The development executable is covered in the Windows setup document. This local command does not produce the downloadable installer. Use `python tools/package.py` for that.

## Failure behavior and verification

Use a new output directory each time. Existing package directories/archives are refused. Failures stop the script and leave an `INCOMPLETE` marker in a partially staged directory. No application datasets or settings are packaged. `--smoke` uses isolated temporary settings and a nonexistent synthetic dataset path; use it for startup verification without opening private data.

Qt references: [system color scheme](https://doc.qt.io/qt-6/qstylehints.html#colorScheme-prop), [macOS deployment](https://doc.qt.io/qt-6/macos-deployment.html), [Windows deployment](https://doc.qt.io/qt-6/windows-deployment.html). Actual verification is recorded in [project status](../doc/status.md).
