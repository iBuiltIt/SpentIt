# Releasing iSpentIt

For the Windows Store package, follow [Microsoft Store distribution](microsoft-store.md).
It has its own checksums, approval and submission. The steps below publish
the three direct downloads on GitHub.

Use the Mac to coordinate the release. Push the tag first so the owner can
build Windows and Linux while the Mac package is being signed. **Publishing
the stable GitHub release makes the update visible to installed apps.**
Pushing a tag or saving a draft does not. See [update checks](updates.md).

Run commands from the repository root. Mac examples use one shell session
with Git, an authenticated GitHub CLI (`gh`) and the
[packaging prerequisites](../packaging/README.md#distribution).
Replace `X.Y.Z` throughout with the agreed version, without a leading `v`.
Stop if a command fails. Check the current state before retrying.

## 1. Prepare the version

Get the owner's Go for the change. Confirm the intended commits, permission
to push `main` and the tag, and permission to sign and submit **both the app
and DMG to Apple**. Publication needs separate approval after review.

```sh
version=X.Y.Z
tag="v$version"
repo=iBuiltIt/iSpentIt
git status -sb
git remote get-url origin
git fetch origin --tags
git ls-remote origin refs/heads/main "refs/tags/$tag"
gh release list --repo "$repo" --limit 10
```

Start on a clean `main`. Review any difference from `origin/main`. If the
tag or release exists, inspect it before proceeding. Never move a published
tag. Resume an interrupted release from the same commit or use a new version.

- Set `project(iSpentIt VERSION …)` in [CMakeLists.txt](../CMakeLists.txt).
  Update the application version in [building](building.md),
  [release schema](release-schema.md) and the opening of [status](status.md).
  Keep the last published release section until the new downloads are live.
  A version bump leaves database and JSON versions and historical test fixtures alone.
- Review the [release verification requirements](status.md#release-verification),
  [test runner](building.md#application) and [recovery checks](hardening.md#recovery-and-native-verification).
  Record coverage, platform limits and any owner-directed exceptions. Review
  existing results before scheduling work. Avoid repeating a full suite for
  each packaging, signing or documentation step.
- For updater changes, exercise **Install** on a disposable app with a
  synthetic file. Verify download, checksum, close, helper handoff, signature
  checks, replacement and relaunch. Check that rejection and an unavailable
  verifier leave the original app intact. An older installed app runs its
  own helper. If it cannot install the fix, lead the notes with manual steps
  as in [1.0.6](https://github.com/iBuiltIt/iSpentIt/releases/tag/v1.0.6).

Before tagging, review the [platform notice inventories](../third_party/notices/README.md)
and resolve any changed dependencies. Run the two offline notice and packaging
test commands in that guide. Check the source and rebuilding instructions
against the proposed release.

## 2. Commit, tag and notify the owner

Commit any approved code and tests too. Review the staged diff before committing.
The example stages the four version files for a version-only commit.

```sh
git add CMakeLists.txt doc/building.md doc/release-schema.md doc/status.md
git diff --cached --check
git diff --cached
git commit -m "Bump iSpentIt version to $version."
git status -sb
commit=$(git rev-parse HEAD)
git tag "$tag" "$commit"
git push --atomic origin refs/heads/main "refs/tags/$tag"
git ls-remote origin refs/heads/main "refs/tags/$tag"
```

Both remote hashes must equal `$commit`. **Notify the owner immediately**
with the tag, commit and checkout commands. They can start both builds now.

## 3. Build all three installers from the tag

On each build host, check for a clean working tree and compare the local
commit with the announced hash. Use these commands on Windows and Linux.

```sh
git fetch origin --tags
git switch --detach vX.Y.Z
git status --short
git rev-parse HEAD
```

### Mac (Apple Silicon)

Use a fresh output directory. The keychain profile below is the one used
for 1.0.6. Use the configured label on another Mac. Keep credentials out
of the repository and logs. Give the package command desktop access for
the smoke launch. A plain package command produces a development ZIP.

```sh
mac="iSpentIt-$version-macos-arm64.dmg"
win="iSpentIt-$version-windows-x64-setup.exe"
linux="iSpentIt-$version-linux-x64-setup.run"
out="dist/$version"
APPLE_NOTARY_PROFILE=machines-notary python3 tools/package.py --dist "$out" --sign --smoke
```

Stop on failure or an `INCOMPLETE` marker. Confirm the build revision,
version, rules and update checks enabled, diagnostics off, successful file
creation, and **two** accepted notarizations with validated stapled tickets.
Verify the final image and the app inside it. Use the updater's absolute
Gatekeeper path. A successful check through the shell search path alone
missed the 1.0.4 and 1.0.5 bug.

```sh
(
  set -e
  cd "$out"
  shasum -a 256 -c SHA256SUMS
  hdiutil verify "$mac"
  codesign --verify --strict "$mac"
  xcrun stapler validate "$mac"
  /usr/sbin/spctl --assess --type open --context context:primary-signature "$mac"
  mountpoint=$(mktemp -d)
  hdiutil attach -readonly -nobrowse -mountpoint "$mountpoint" "$mac"
  trap 'hdiutil detach "$mountpoint" && rmdir "$mountpoint"' EXIT
  app="$mountpoint/iSpentIt.app"
  test "$(readlink "$mountpoint/Applications")" = /Applications
  test "$(plutil -extract CFBundleShortVersionString raw "$app/Contents/Info.plist")" = "$version"
  codesign --verify --deep --strict "$app"
  xcrun stapler validate "$app"
  /usr/sbin/spctl --assess --type execute "$app"
)
```

After success, copy the DMG to the root of `dist/`. Keep the original
checksum file in the version directory. Investigate any existing file
with the same name before replacing it.

```sh
cp -n "$out/$mac" dist/
cmp "$out/$mac" "dist/$mac"
wc -c "$out/$mac"
```

### Windows x64 (PowerShell)

Install Inno Setup 6 and follow the [Windows setup](windows-development-setup.md)
and [installer instructions](../packaging/README.md#windows-installer).
Use `--sign` only when configured for Authenticode.

```powershell
python tools/package.py
$file = Get-Item 'dist/iSpentIt-X.Y.Z-windows-x64-setup.exe'
$file.Length
Get-FileHash -Algorithm SHA256 $file.FullName
```

### Linux x86-64

Use the [Linux setup](linux-development-setup.md) and
[Linux packaging instructions](../packaging/README.md#linux-installer).

```sh
python3 tools/package.py
wc -c dist/iSpentIt-X.Y.Z-linux-x64-setup.run
sha256sum dist/iSpentIt-X.Y.Z-linux-x64-setup.run
```

After each native package succeeds, send its filename, byte count and
SHA-256 from that build host. Copy the EXE and RUN into the Mac's `dist/`
without overwriting the Mac's checksum files.

For each installed candidate, complete the [notice and rebuild checks](licensing.md#packaging)
and record the inventory with the verification evidence. Keep this evidence
outside the public installer assets.

## 4. Assemble four assets and review the notes

On the Mac, compare all three sizes and hashes with the original build
records. If a value differs or is missing, resolve it before publication.
Hashing a copied file twice cannot establish that it matches the source.

```sh
(cd dist && wc -c "$mac" "$win" "$linux" && shasum -a 256 "$mac" "$win" "$linux")
```

The packager retains entries for other filenames, including old versions.
If `dist/SHA256SUMS` already exists, inspect the filenames and save a copy
under the version they identify (for example, `dist/SHA256SUMS-1.0.6`).
Generate a fresh manifest with exactly three lines, each containing a
lowercase hex digest, two spaces and the bare filename.

```sh
(
  set -e
  cd dist
  sums=$(mktemp ./SHA256SUMS.XXXXXX)
  shasum -a 256 "$mac" "$win" "$linux" > "$sums"
  shasum -a 256 -c "$sums"
  mv "$sums" SHA256SUMS
)
```

Write the release body in `build/release-$version/notes.md` (create the
directory if needed). GitHub supplies the title. Describe user-visible
changes, compatibility and any manual steps. Show the owner the notes and
checksum results. **Wait for explicit publication approval.**

## 5. Upload, verify and publish

Upload only the three installers and `SHA256SUMS`. Never upload all of
`dist/`. It also contains older files and local build output.

```sh
gh release create "$tag" --repo "$repo" --verify-tag --draft \
  --title "iSpentIt $version" --notes-file "build/release-$version/notes.md" \
  "dist/$mac" "dist/$win" "dist/$linux" dist/SHA256SUMS
gh api "repos/$repo/releases" --jq ".[] | select(.tag_name == \"$tag\") |
  {id, tag_name, name, draft, prerelease, body, assets: [.assets[] | {name, state, size, digest}]}"
(cd dist && wc -c SHA256SUMS && shasum -a 256 SHA256SUMS)
```

Check the draft ID, tag, title, approved body, `draft=true` and
`prerelease=false`. Compare all four uploaded sizes and GitHub digests with
the local files, including `SHA256SUMS`. If a digest is missing, download
the draft asset and compare bytes. Resolve any mismatch while still in draft.
Use the verified draft's numeric ID in place of `DRAFT_ID`.

```sh
gh api --method PATCH "repos/$repo/releases/DRAFT_ID" -F draft=false -f make_latest=true
gh api "repos/$repo/releases/latest" --jq '{tag_name, html_url, draft, prerelease, assets: [.assets[].browser_download_url]}'
```

Confirm the latest stable tag and four exact download URLs. Fetch the
public files without authentication and compare each with its local copy.

```sh
(
  set -eo pipefail
  for asset in "$mac" "$win" "$linux" SHA256SUMS
  do
    curl --fail --silent --show-error --location --proto '=https' \
      "https://github.com/$repo/releases/download/$tag/$asset" | cmp - "dist/$asset"
  done
)
```

Report any discrepancy immediately. After verification, give the owner the
release link and update [project status](status.md) with the publication
date, tag, commit, asset links, results and unverified platforms. Keep
post-release documentation changes separate from the published tag.
