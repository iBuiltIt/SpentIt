# Licensing and distribution

iSpentIt is released under the [Unlicense](../LICENSE). Third-party components keep their own terms.

## Dependencies

Qt, SQLCipher, and PCRE2 keep their own notices. Package the texts for the
versions actually shipped. An iSpentIt license cannot erase them. Prefer
LGPL-available Qt modules and dynamic linking, and meet the notice and
relinking obligations when distributing. Avoid GPL-only Qt modules.

## Microsoft Store and Mac App Store decision

On 2026-12-22, the owner and Codex agreed to keep iSpentIt under the
Unlicense and use Qt under [LGPLv3 §4(d)(0)](../third_party/notices/LGPL-3.0-only.txt)
for both desktop stores. We accept a documented way to rebuild and run
iSpentIt with modified Qt outside the store. Users need not be able to
replace Qt inside the signed store copy. A separate object archive is
unnecessary when the complete source is sufficient to relink.

For each release, point users from the store listing and About to the
matching iSpentIt and Qt sources, including any patches, build scripts and
instructions. Verify that users can rebuild, install and run the modified
app without our signing credentials. Keep the offline notices and check
that the applicable store terms preserve LGPL rights, including modification
and reverse engineering to debug those modifications.

This settles the project's approach. Revisit it only if a concrete license,
store term or technical constraint calls it into question. Other free Qt
apps in a store do not establish which license they use.

## About

About shows the application identity and version, **© 2026 Stefan Wessels**,
and offline third-party notices. **License and terms** names the Unlicense,
summarizes its permissions, and refers to [LICENSE](../LICENSE) for the full
terms. Notices must work without a network.
Selecting another component opens its notice at the top.

## Packaging

See [platform packaging](../packaging/README.md) for build, signing,
notarization, file associations and deployment requirements. Publication
requires explicit owner approval.

The [offline catalog and inventory guide](../third_party/notices/README.md)
records the platform inputs. Distribution builds enable
`ISPENTIT_PACKAGE_NOTICES`. Both Windows channels share a profile. The
custom Mac build selects its own dependencies independently of Homebrew.
Development builds keep the coverage warning. Do not distribute a development
build or suppress an inventory error. Review changes against the actual files.

For every candidate, compare the final installed tree with the reviewed
profile, including the executable's embedded notices and all indexed files.
Open **About → Third-party software…** offline. Check the Qt version, platform
libraries and **Source and rebuilding**. Retain the matching source tag,
dependency sources, patches, inventory and checksums. Verify the actual source
URLs before publication and use the same versioned link in the store listing.
The separate currency terms and applicable store and toolchain agreements
still need review. An automated inventory check cannot grant rights.

## Rebuilding with modified Qt

Use the iSpentIt release tag shown in About, for example `vX.Y.Z` for release
X.Y.Z. For a prerelease use the exact build revision and local changes. About
lists the Qt archives for the build. Preserve that version and target
architecture, apply your Qt changes, then build the shared libraries and
plugins into a separate prefix. Use the matching compiler and Qt modules.
The Mac [14.4 recipe](../tools/build_macos_14_4.py) records the dependency
versions and Qt build options. For Windows and Linux use the matching Qt
desktop toolchain with Qt Base, Shader Tools, Declarative and SVG, plus Qt
Wayland on Linux.

Prepare SQLCipher and PCRE2 using [Building](building.md), the
[Windows guide](windows-development-setup.md) or the
[Linux guide](linux-development-setup.md). Use the application command there
with a fresh build directory. Replace the Qt prefix in `CMAKE_PREFIX_PATH`
and set `Qt6_DIR` to the modified prefix's `lib/cmake/Qt6`. Keep other
dependency paths. Leave the Store and package options off. Build
`ispentit_import_experiment` and run the resulting iSpentIt executable
outside the store. On Windows put the new Qt bin directory first on PATH.
On Linux update QT_ROOT, the build RPATH and LD_LIBRARY_PATH together.
On macOS use the new Qt prefix ahead of Homebrew. No publisher signing
identity or modification of an installed store copy is needed for this build.

For release verification, use an identifiable change to Qt, confirm the loaded
libraries and the change in the running application, then create and reopen a
synthetic file. Record the toolchain, commands, result and any local platform
steps. A normal build using unchanged Qt does not verify this exercise.
