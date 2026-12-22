# Offline third-party notices

[manifest.json](manifest.json) selects shared entries, a Qt source catalog and
a deployment profile. Paths in this source file are relative to this directory.
[sha256.json](sha256.json) pins each input relative to `third_party`. Keep a
single copy of identical text. The [generator](../../tools/prepare_about.py)
uses these records for About and for a **resolved** manifest inside Licenses.
All paths in the installed manifest are relative to Licenses. Its hashes cover
the actual files, including the application license and rebuild directions.

## Reviewed inputs

The reference inventories are the direct 1.0.7 releases at `c7e695a`.
The Windows development MSIX at `4cce5b4` had the same 83 third-party DLL
contents as the EXE installer. The following files pin third-party hashes,
first-party binary paths, the selected notices and the combined asset digest.

| Profile | Qt | Binary paths | Other shipped libraries |
| --- | --- | ---: | --- |
| [Windows x64](Windows.json), direct and Store | 6.8.3 | 87 | OpenSSL 3.5.2, Microsoft runtimes, Direct3D, Mesa and LLVM |
| [Linux x64](Linux.json) | 6.8.3 | 116 | ICU 73.2, OpenSSL 3.0.13, PCRE2 10.49 |
| [macOS arm64](Darwin.json), custom 14.4 build | 6.12.0 | 118 | Both OpenSSL versions, text and image libraries from the [build recipe](../../tools/build_macos_14_4.py) |

A profile is an inventory for one distribution. A new CPU, distribution,
toolchain or rebuilt library can require a separate review. Development
configurations warn about incomplete coverage. Only the Homebrew development
path uses installed formula revisions.

## Text provenance

- [SQLCipher](../sqlcipher/README.md) 4.19.0 supplies its license and the
  SQLite 3.53.4 public-domain statement. [PCRE2](../pcre2/README.md) 10.49
  supplies the application license. Qt Core 6.8.3's embedded PCRE2 10.45 is
  accounted for in its own catalog.
- The [Qt 6.8.3 archive](https://download.qt.io/archive/qt/6.8/6.8.3/submodules/)
  supplies Qt Base, Declarative, SVG and Wayland attribution JSON and its
  referenced texts. [The offline importer](../../tools/qt_notice_catalog.py)
  pins all four archive hashes. It excludes tests and unrelated platforms and
  retains a labeled superset of optional code, including the 21 Wayland
  protocol records. LGPLv3 and GPLv3 match all four archives. Qt Base's JPEG
  record says 3.1.0, but the shipped plugins and source configuration identify
  3.0.3. The importer checks that configuration.
- The 6.12.0 Base and Declarative catalogs retain the runtime-source superset
  and record upstream paths from [qtbase](https://github.com/qt/qtbase/tree/v6.12.0)
  and [qtdeclarative](https://github.com/qt/qtdeclarative/tree/v6.12.0).
  Qt Gui carries the XSVG and MD4C 0.5.3 entries. Qt's source alternatives
  for JPEG, PNG and PCRE2 do not identify the separately deployed libraries.
  Use the standalone rows for the shipped versions. The Apple build uses
  the pinned upstream versions in the build recipe. Cross-check its Qt SPDX
  records, headers, library versions and deployment contents. The standalone
  texts originated from matching macOS packages. FreeType includes its
  [FTL](https://github.com/freetype/freetype/blob/VER-2-15-0/docs/FTL.TXT).
  GLib, gettext and separate MD4C 0.6.0 belong to the Homebrew profile only.
- Each JPEG file combines LICENSE.md and README.ijg from libjpeg-turbo
  [3.0.3](https://github.com/libjpeg-turbo/libjpeg-turbo/tree/3.0.3)
  or [3.2.1](https://github.com/libjpeg-turbo/libjpeg-turbo/tree/3.2.1).
  The manifest includes the IJG acknowledgment. ICU uses the full upstream
  [73.2 license](https://github.com/unicode-org/icu/blob/release-73-2/icu4c/LICENSE)
  or the matching 79.1 prefix license, including third-party data terms.
- The identical Apache text for OpenSSL 3.5.9 and 4.1.0 also matches
  [3.5.2](https://github.com/openssl/openssl/blob/openssl-3.5.2/LICENSE.txt)
  and [3.0.13](https://github.com/openssl/openssl/blob/openssl-3.0.13/LICENSE.txt).
- The Windows renderer matched Qt's opengl32sw.dll. It identifies Mesa
  11.2.2 and LLVM 3.6.2. Use [Qt's three renderer license blocks](https://doc.qt.io/qt-6.8/qt-attribution-llvmpipe.html)
  and the [LLVM release license](https://releases.llvm.org/3.6.2/LICENSE.TXT).
- The MSIX copies of d3dcompiler_47.dll, dxcompiler.dll and dxil.dll matched
  the Windows SDK's `Redist/D3D/x64` files byte for byte on 2026-12-22.
  All three appear on the [SDK distribution list](https://learn.microsoft.com/en-us/legal/windows-sdk/redist).
  DXC includes [LICENSE.TXT](https://github.com/microsoft/DirectXShaderCompiler/blob/21d28f727/LICENSE.TXT)
  and [ThirdPartyNotices.txt](https://github.com/microsoft/DirectXShaderCompiler/blob/21d28f727/ThirdPartyNotices.txt)
  from revision 21d28f727 plus LICENCE-MIT.txt from
  [Microsoft.Direct3D.DXC 1.9.2602.17](https://www.nuget.org/packages/Microsoft.Direct3D.DXC/1.9.2602.17).
  The NuGet binaries differ from the SDK binaries. The five runtime DLLs
  matched `VC/Redist/MSVC/14.44.35112/x64/Microsoft.VC143.CRT` and report
  file version 14.44.35211.0. See the [Visual Studio redistribution list](https://learn.microsoft.com/en-us/visualstudio/releases/2026/redistribution).
  Preserve the files unchanged. These lists are subject to the applicable
  Microsoft license terms. The open-source texts do not license the entire SDK.

## Updating and checking

1. Identify the actual deployed files, including plugins and QML. Check embedded
   libraries through Qt attribution records, build configuration and version
   markers. Keep OS dependencies and build tools distinct. Review any changes
   to the [currency reference data](../iso4217/README.md) separately.
2. Pin the new text and its origin. Update the manifest and verify the SHA-256
   digest against the reviewed input. For the four pinned 6.8.3 archives run
   `python3 tools/qt_notice_catalog.py ARCHIVES DESTINATION` with their original
   filenames and an existing empty destination. Compare before replacing files.
3. Inspect the proposed inventory with
   `python3 tools/notice_inventory.py Darwin PATH/TO/iSpentIt.app/Contents`.
   For Linux or Windows pass that platform name and the staged application
   directory. The command prints a candidate and never rewrites the baseline.
   Review every difference against the originating distribution before adopting
   it. A failed package leaves the stage available for inspection.
4. Run `python3 tests/tools/notices.py` and `python3 tests/tools/windows_packaging.py`.
   Rebuild the affected packages and follow [release checks](../../doc/licensing.md#packaging).

Windows and Linux pins use full binary SHA-256. Mac hashes span the first
file-backed section through the start of __LINKEDIT, excluding rewritten
load commands and signatures. These are dependency change checks. Keep
normal platform signing and archive verification. The asset digest covers
sorted relative paths and hashes or resolved internal symlink targets.
Application binaries are tracked by path because every new build changes
them. First-party controls, launcher assets, package metadata and signatures
are excluded from the asset digest. The profile hash uses the fixed version
token `review` so an application-only version increase does not repin libraries.
