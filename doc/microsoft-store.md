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

**Verification as of 2026-12-22.** Both updater configurations built and
passed startup, synthetic creation and updater checks on macOS. The packaging
tests simulate Windows tools. Native MakeAppx validation, installation,
cross-installation locking and Store certification remain unverified.

## Build on Windows x64

1. Follow [release preparation](releasing.md#1-prepare-the-version) and
   [Windows setup](windows-development-setup.md), including SQLCipher.
   Use the approved clean commit and record its hash for release builds.
   Install the Windows SDK with MakeAppx. Use an x64 Visual Studio Developer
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
and `ISPENTIT_UPDATES=OFF`. The staged executable must create a synthetic
file with development libraries hidden and report `GitHub updates OFF`.
The ordinary setup EXE must report `GitHub updates ON`.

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
   Supply listing assets, age ratings, support and privacy links. Explain
   `runFullTrust` for the existing Win32 Qt desktop executable and provide
   synthetic test instructions. Record unverified checks explicitly.
5. With owner approval, upload the verified unsigned MSIX to the reserved
   product in Partner Center. Select the [manual publishing hold](https://learn.microsoft.com/en-us/windows/apps/publish/publish-your-app/msix/manage-submission-options)
   before submitting for certification. Review the result with the owner.
   Wait for explicit publication approval before selecting **Publish now**.
   Verify the listing and Store installation, then record the version,
   commit, uploaded hash and native results in [project status](status.md).
