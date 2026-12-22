# Microsoft Store distribution

The owner reserved **iSpentIt** for Windows desktop under **iBuiltIt**.
The public [Partner Center identity](https://learn.microsoft.com/en-us/windows/apps/publish/view-app-identity-details)
must match the [package manifest](../packaging/windows/AppxManifest.xml.in).

| Field | Value |
| --- | --- |
| Package/Identity/Name | `iBuiltIt.iSpentIt` |
| Package/Identity/Publisher | `CN=024B7380-73B1-45D0-92ED-BFD725B6A8EA` |
| Package/Properties/PublisherDisplayName | `iBuiltIt` |
| Store ID | [9N6MXGP735X1](https://apps.microsoft.com/detail/9N6MXGP735X1) |

Keep credentials, private keys, tokens and verification documents out of Git.
The Store ID identifies the listing. Keep the same package identity across
updates. The reservation does not establish certification or publication.

## First use and privacy

Only the Microsoft Store edition asks for permission to store and process
financial information. Before any document probe, automatic reopening,
Explorer activation or statement import, it shows **Your data, your choice.**
The user can read the [bundled privacy policy](../PRIVACY.md) offline and
return without agreeing. Quit, Escape from the first screen and closing the
window exit without opening a file or saving consent.

**I agree and wish to continue** saves the current consent revision in
the user's application settings. A failed save stops startup and reports
the error. Successful agreement resumes the original launch, including a
requested file in preference to the remembered one. A missing or unrecognized
revision prompts again. A change to the scope of data processing requires
reviewing the revision. No document format or database setting is involved.

Check first launch with a fresh Windows test profile and synthetic files.
Try quitting before agreement, reading the policy, opening a path containing
spaces from Explorer and restarting after agreement. Confirm that the direct
download skips consent and that both editions offer **About → Privacy policy…**.

## Development MSIX verification

On 2026-12-22 UTC, MakeAppx built and validated the unsigned x64 package on
Windows. The manifest matched the reserved identity above. The build string
in the packaged `iSpentIt.exe` matched the Windows checkout.

| Unsigned package | Verified value |
| --- | --- |
| Filename | `iSpentIt-1.0.7-windows-x64.msix` |
| Manifest version | `1.0.7.0` |
| Build | `05c5979 (Release)` |
| Size | 68,297,813 bytes |
| SHA-256 | `19eb945bf088d0fba34407ddf1db207e01a295bb28479987e5e55217d02397c7` |

This build includes numbered rule positions and **Move…**, added after the
[GitHub 1.0.7 release](status.md#github-release-107--2026-12-21-utc).
Keep it for upgrade testing. Build a fresh 1.0.8 package for publication.

The Windows checks used a separate copy signed with a temporary certificate.

- Installation and Start menu registration succeeded. The app created a
  synthetic file and opened Rules. Settings showed no GitHub update controls.
- With the MSIX and direct-download versions installed, each refused to open
  the same synthetic document while the other held it open.
- Uninstall preserved the document. The temporary key and certificate were
  removed. The original unsigned package still matched its exact filename
  and SHA-256 entry in `dist/ms-store/SHA256SUMS`.

### PerMonitorV2 verification

The Windows App Certification Kit (WACK) reported a DPI awareness warning
on a signed copy of the original package. On 2026-12-22 UTC both Windows
channels were rebuilt with [PerMonitorV2](../packaging/windows/iSpentIt.manifest)
in the executable manifest. Both retained `asInvoker` and `uiAccess="false"`,
passed synthetic file creation and reported the expected GitHub update
settings. Both staged processes and main windows reported PerMonitorV2
at 96 DPI over RDP. Mixed-DPI monitor transitions remain unverified.

The separate unsigned development rebuild was still version `1.0.7.0`
(`05c5979-dirty (Release)`, 68,297,988 bytes, SHA-256
`9c1eaea5635fecd2515bb77de6432779e275a88f8b489bcdd2c1617c98e20296`).
WACK 10.0.26100.9457 reported **PASS** on a separately signed copy without
deployment. All 13 required tests passed, including DPI awareness. Ten of
11 optional tests passed. **Blocked executables** still failed with the
same 24 messages. Both unsigned packages retained their original checksums.

Both updater configurations also passed startup, synthetic file creation
and updater checks on macOS. The automated packaging tests simulate Windows
tools.

### Blocked executables investigation

The PerMonitorV2 report in `dist/pmv2-20261221-234609/wack/WACK.xml`
contains 24 findings. The Windows investigation accounted for all of them.

| Count | Finding | Evidence |
| --- | --- | --- |
| 5 | Strings in `iSpentIt.exe` | Every exact occurrence of `CSi`, `rEG`, `dNx`, `cDB` and `cMD` fell within compressed PNG data in embedded manual screenshots or application artwork. The original image bytes and PNG chunk checksums verified. |
| 14 | Strings in third-party DLLs | Incidental byte matches. |
| 5 | Process-launch APIs | Genuine imports in `Qt6Core.dll`, `qwindows.dll` and `opengl32sw.dll`. |

The only EXE in the MSIX was `iSpentIt.exe`. It had no process-launch
imports or GitHub updater command. Windows Job Object accounting detected
no child processes during startup and synthetic document creation. Other
workflows could exercise different library code. Full Windows S mode
compatibility remains unverified.

[Microsoft classifies optional Desktop Bridge tests as informational for Store onboarding](https://learn.microsoft.com/en-us/windows/uwp/debug-test-perf/windows-desktop-bridge-app-tests#required-versus-optional-tests).
Keep the implementation unchanged. Compare the release candidate's report
with these findings and investigate any differences.

### Remaining verification

Before submission, rerun WACK on the release candidate and test an
in-place MSIX upgrade, password handling, recovery and the full Rules
workflow. Check that Explorer opens both `.ispentit` and `.spentit` files
with spaces in their paths. Store certification and publication are pending.

## Build on Windows x64

1. Follow [release preparation](releasing.md#1-prepare-the-version) and
   [Windows setup](windows-development-setup.md), including SQLCipher.
   Use the approved clean commit and record its hash for release builds.
   Install the Windows SDK with MakeAppx and mt.exe. Use an x64 Visual Studio Developer
   PowerShell from the repository root.
2. Use a new three-part project version for each Store update. The packager
   appends `.0` for the [Store-reserved fourth component](https://learn.microsoft.com/en-us/windows/apps/publish/publish-your-app/msix/app-package-requirements).
   Each project component must fit in 0–65535 and the major must be positive.
3. Run the following commands. Stop on any failure or an `INCOMPLETE` marker.

```powershell
Get-Command MakeAppx.exe -ErrorAction Stop
python tests/tools/windows_packaging.py
if ($LASTEXITCODE -ne 0) { throw 'Packaging tests failed' }
python tools/package.py --ms-store
if ($LASTEXITCODE -ne 0 -or (Test-Path dist/ms-store/INCOMPLETE)) { throw 'Store package incomplete' }
```

The script builds in `build-package/ms-store/` and stages the same Qt, QML,
runtime libraries and license files as the [Windows installer](../packaging/README.md#windows-installer)
in `dist/ms-store/iSpentIt/`. Custom `--build-dir` and `--dist` roots also get
the `ms-store/` suffix. The Release build requires rules on, diagnostics off
and `ISPENTIT_UPDATES=OFF` with `ISPENTIT_MS_STORE=ON`. The staged executable
must create a synthetic file with development libraries hidden and report
`GitHub updates OFF` and `Store consent ON`. The ordinary setup EXE must
report `GitHub updates ON` and `Store consent OFF`. Store package checks
load the privacy screen without displaying it or recording consent. They
use isolated settings, reject file arguments and skip interactive startup.

The build renders the installed light icon at 44, 50 and 150 pixels.
[MakeAppx](https://learn.microsoft.com/en-us/windows/msix/package/create-app-package-with-makeappx-tool)
packs the staged directory with validation enabled. The unsigned output is
`dist/ms-store/iSpentIt-X.Y.Z-windows-x64.msix`. Microsoft signs the Store
package. The command rejects `--sign`, `--identity` and `--skip-build`.
It does not submit anything.

## Verify and submit

1. Replace `X.Y.Z` with the approved version. Compare the file size and
   SHA-256 from the build host with the copy to upload. Check the exact
   filename in the Store checksum file. Keep both the MSIX and its checksum
   out of the [GitHub release assets](releasing.md#4-assemble-four-assets-and-review-the-notes).

```powershell
$file = Get-Item 'dist/ms-store/iSpentIt-X.Y.Z-windows-x64.msix' -ErrorAction Stop
$file.Length
$hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $file.FullName).Hash
if ((Get-Content dist/ms-store/SHA256SUMS -ErrorAction Stop) -notcontains "$hash  $($file.Name)") {
    throw 'Store checksum mismatch'
}
$hash
```

2. Follow the [release checks](status.md#release-verification) and
   [MSIX readiness checklist](https://learn.microsoft.com/en-us/windows/apps/publish/store-readiness-checklist).
   Use a disposable Windows test machine and a separately signed test copy
   with a matching publisher. Keep the upload artifact unchanged. Run the
   Windows App Certification Kit. Test install, upgrade, uninstall, password
   handling, recovery and the current rules workflow with synthetic files.
   Confirm the Settings update controls are absent. Check Explorer opening
   for both `.ispentit` and `.spentit`, including paths with spaces.
3. Verify [document locks](document-locking.md) with both the Store and
   direct-download versions installed. Open the same synthetic file in both
   orders. The second process must refuse concurrent access. Confirm both
   use the same persistent lock directory and that uninstall preserves the
   documents. Stop if packaging isolates the locks.
4. Review [Store policies](https://learn.microsoft.com/en-us/windows/apps/publish/store-policies),
   account eligibility, privacy, consent, encryption declarations and the
   [source and relinking requirements](licensing.md#microsoft-store-and-mac-app-store-decision).
   Check the [installed notice inventory](licensing.md#packaging) offline.
   Include the matching source and rebuild link in the listing, for example
   `https://github.com/iBuiltIt/iSpentIt/blob/vX.Y.Z/doc/licensing.md#rebuilding-with-modified-qt`
   with the submitted version. Verify the published tag first.
   Supply listing assets, age ratings and the [privacy policy](../PRIVACY.md).
   Explain `runFullTrust` for the existing Win32 Qt desktop executable and
   provide synthetic test instructions. Record unverified checks explicitly.
5. With owner approval, upload the verified unsigned MSIX to the reserved
   product in Partner Center. Select the [manual publishing hold](https://learn.microsoft.com/en-us/windows/apps/publish/publish-your-app/msix/manage-submission-options)
   before submitting for certification. Review the result with the owner.
   Wait for explicit publication approval before selecting **Publish now**.
   Verify the listing and Store installation, then record the version,
   commit, uploaded hash and native results in [project status](status.md).
