# Project status

iSpentIt 1.0.8 uses rules database version 2. Authenticated version-1 files
upgrade transactionally. The rules-off build still writes version 69. iSpentIt
JSON exchange remains version 1. See [release schema](release-schema.md) and
[file exchange](file-exchange.md). For implementation work, use the
[contract index](README.md) and [build and test guide](building.md).

## GitHub release 1.0.8 — 2026-12-22 UTC

[iSpentIt 1.0.8](https://github.com/iBuiltIt/iSpentIt/releases/tag/v1.0.8)
was published as the latest stable release from tag `v1.0.8` at
commit [`9848791`](https://github.com/iBuiltIt/iSpentIt/commit/98487918f8006802f200a9ad66450892c7d4d9bd).
In iSpentIt 1.0.7, choose **Check for updates now** in Settings, then
**Install**. Users of SpentIt 1.0.6 or earlier need to install manually.

- [Mac Apple Silicon DMG](https://github.com/iBuiltIt/iSpentIt/releases/download/v1.0.8/iSpentIt-1.0.8-macos-arm64.dmg)
- [Windows x64 installer](https://github.com/iBuiltIt/iSpentIt/releases/download/v1.0.8/iSpentIt-1.0.8-windows-x64-setup.exe)
- [Linux x86-64 installer](https://github.com/iBuiltIt/iSpentIt/releases/download/v1.0.8/iSpentIt-1.0.8-linux-x64-setup.run)
- [SHA256SUMS](https://github.com/iBuiltIt/iSpentIt/releases/download/v1.0.8/SHA256SUMS)

All three installers matched their build hosts’ sizes and SHA-256 hashes.
The packaged dependencies and offline notices matched the reviewed profiles.
GitHub reported matching sizes and digests for all four assets. All four
public downloads matched the staged files byte for byte.

Apple notarized the signed Mac app and DMG. Both passed stapled ticket
and Gatekeeper checks on macOS 27.2.1. All 300 Mac Release tests passed
with default fault sweeps. The updater, Rules and native dark Help tests
also passed with GitHub updates enabled. A disposable build of the 1.0.7
Mac updater downloaded and verified the public 1.0.8 installer, closed a
synthetic file, replaced the test app and relaunched in smoke mode.

Native Windows and Linux direct-install workflows, recovery and full
release suites remain unverified here, as does launch on macOS 14.4.

## Microsoft Store preparation — 2026-12-22 UTC

The [Windows x64 development MSIX](microsoft-store.md#development-msix-verification)
uses version `1.0.7.0` at commit `05c5979`. It includes numbered rule
positions and **Move…**, added after `v1.0.7`. A separately signed test copy
passed installation, synthetic file creation, cross-installation locking
in both directions and document preservation on uninstall. The unsigned
original matched its recorded SHA-256.

The [PerMonitorV2 rebuild](microsoft-store.md#permonitorv2-verification)
passed all 13 required Windows App Certification Kit tests. The
[Blocked executables investigation](microsoft-store.md#blocked-executables-investigation)
accounted for all 24 findings in the failed optional test. Full Windows
S mode compatibility remains unverified. Repeat the kit checks on the
1.0.8 Store package before submission. The remaining native
workflows and Store submission are pending.

## GitHub release 1.0.7 — 2026-12-21 UTC

[iSpentIt 1.0.7](https://github.com/iBuiltIt/iSpentIt/releases/tag/v1.0.7)
was published as the latest stable release from tag `v1.0.7` at
commit [`c7e695a`](https://github.com/iBuiltIt/iSpentIt/commit/c7e695a4d49deef1898c4cf155ff0d26692183b7).

**A [manual installation](updates.md#installing-107) is required on all three platforms.**
The renamed app opens existing `.spentit` files. New files use `.ispentit`.
Settings and saved credentials do not carry over.

- [Mac Apple Silicon DMG](https://github.com/iBuiltIt/iSpentIt/releases/download/v1.0.7/iSpentIt-1.0.7-macos-arm64.dmg)
- [Windows x64 installer](https://github.com/iBuiltIt/iSpentIt/releases/download/v1.0.7/iSpentIt-1.0.7-windows-x64-setup.exe)
- [Linux x86-64 installer](https://github.com/iBuiltIt/iSpentIt/releases/download/v1.0.7/iSpentIt-1.0.7-linux-x64-setup.run)
- [SHA256SUMS](https://github.com/iBuiltIt/iSpentIt/releases/download/v1.0.7/SHA256SUMS)

All three installers matched the original build sizes and SHA-256 hashes.
All four public downloads matched the staged files byte for byte. Apple
notarized the signed Mac app and DMG. Both passed ticket and Gatekeeper
checks. The packaged app created a synthetic file on macOS 27.2.1.

All 300 Mac Release tests passed, including three UI tests that passed on
serial rerun after two failures and a timeout under concurrent load.
The new build opened and verified synthetic 1.0.6 files with and without
passwords. A simulated 1.0.8 release selected the expected installers on
all three platforms. Native Windows and Linux workflows and launch on macOS
14.4 were unverified at publication.

## GitHub release 1.0.6 — 2026-12-20 UTC

[SpentIt 1.0.6](https://github.com/iBuiltIt/iSpentIt/releases/tag/v1.0.6)
was published as the latest stable GitHub release from tag `v1.0.6` at
commit [`820776b`](https://github.com/iBuiltIt/iSpentIt/commit/820776b4f5b73aa92f8bfdaa1b233c0bf61ac997).
See [Releasing iSpentIt](releasing.md) for the next release.

**Mac users on 1.0.4 or 1.0.5 need one manual update.** Quit SpentIt,
open the Mac disk image, drag SpentIt to Applications and choose Replace.
Eject the image and open SpentIt from Applications. The older updater
looked in the wrong directory for `spctl` and could report a rejection
before macOS checked the app. Version 1.0.6 fixes [future updates](updates.md).
Windows and Linux users can update as usual.

- [Mac Apple Silicon DMG](https://github.com/iBuiltIt/iSpentIt/releases/download/v1.0.6/SpentIt-1.0.6-macos-arm64.dmg)
- [Windows x64 installer](https://github.com/iBuiltIt/iSpentIt/releases/download/v1.0.6/SpentIt-1.0.6-windows-x64-setup.exe)
- [Linux x86-64 installer](https://github.com/iBuiltIt/iSpentIt/releases/download/v1.0.6/SpentIt-1.0.6-linux-x64-setup.run)
- [SHA256SUMS](https://github.com/iBuiltIt/iSpentIt/releases/download/v1.0.6/SHA256SUMS)

All three installer sizes and SHA-256 hashes matched the original builds.
All four public downloads matched the staged files byte for byte. Apple
accepted the Developer ID–signed app and DMG for notarization. Both passed
stapled ticket and Gatekeeper checks. The disk image checksum verified and
the signed app created a temporary file on macOS 27.2.1. The bundle declares
macOS 14.4 as its minimum. Launch on 14.4 remains unverified.

All 300 Mac Release tests passed with the default fault sweeps. In a separate
live check, a disposable build of the fixed updater reported 1.0.4 to request
the published 1.0.5 download. It verified the download, closed a synthetic
file, replaced the app and relaunched in smoke mode. A missing command and
a simulated denial both preserved the original app and produced distinct messages.

## Verification boundaries

- The 1.0.6 Mac test build used Qt 6.12.1 and the package used Qt 6.12.0.
  Native Windows and Linux workflow results were not recorded here.
- Repeat native installation, recovery, and workflow checks when changing a
  platform package. The Windows suite omits fork-based storage tests. The
  [Windows setup](windows-development-setup.md#tests) records the known
  accessibility failure and the limits of WSL verification.
- The reported native Rules accessibility crash (`EXC_GUARD` through
  `QQuickAccessibleAttached::setName`) remains unconfirmed fixed. A bounded
  accessible-name mitigation is in place. Spoken screen-reader output and
  interactive native export-picker overwrite remain unverified.

## Product scope

The release scope is the existing local workflows and documented import
formats. New financial capabilities, parser dialects, multiline note editing,
and further layout customization need an explicit decision. Current-value
rule matching and explicit imported-original conditions remain deferred.
Moving transactions across accounts or rewriting source associations also
remains deferred and would require an atomic design covering recognition,
relationships and Undo. Automatic cross-currency, fee and broader fuzzy
transfer matching remain outside the supported policy.

Category, undone Review-link, exclusion, and account/opening/currency
histories survive close. Revisit their retention only after finding a
correctness issue or unacceptable growth, with separate approval. See
[session history](session-history-baseline.md).

## Release verification

Before publication, verify the release suites, financial fault and recovery
paths, a copy of a closed file, and key native workflows on each shipped
platform. Publication requires explicit owner approval.
