# Update checks

The [Microsoft Store build](microsoft-store.md) receives updates through the
Store. It and the default development build omit the GitHub updater and
hide the update controls in Settings. Neither reads or changes the GitHub
update preferences. The rest of this page covers direct downloads, which
`tools/package.py` builds with GitHub updates enabled.

## Installing 1.0.7

**Install 1.0.7 manually on all platforms.** Quit SpentIt and download
the installer for your computer from [GitHub Releases](https://github.com/iBuiltIt/iSpentIt/releases).

- **Mac** — Open the DMG, drag iSpentIt to Applications, eject the image,
  and open iSpentIt from Applications.
- **Windows** — Run the downloaded setup EXE.
- **Linux** — Run `sh iSpentIt-1.0.7-linux-x64-setup.run` in the download folder.

Choose **Browse…** and open your existing `.spentit` file with its usual
password if prompted. App settings and saved credentials do not carry over.
Starting with iSpentIt 1.0.7, use **Install** for subsequent updates.

## Check

The Settings page has **Check for updates**. It starts on. **Check for updates
now** runs even when that choice is off.

A launch check runs after the window is up, and only when the choice is on.
It asks GitHub for the latest release of `iBuiltIt/iSpentIt`. Drafts and
pre-releases are ignored. The tag is `v` plus `major.minor.patch`. A network
failure on a launch check stays quiet. **Check for updates now** reports that
iSpentIt is up to date, that a version is available, or that GitHub could not
be reached.

The choice and a skipped version are stored with the other app settings. The
open file is not changed. The check does not send the file.

## Offer

When a newer installer exists for this computer, iSpentIt shows **Install**,
**Skip this version**, and **Stop checking**.

* **Skip this version** stays quiet until a newer version than the skipped one
  is published. **Check for updates now** still shows that version.
* **Stop checking** turns **Check for updates** off.

The installers iSpentIt looks for are:

| Computer | File |
| --- | --- |
| macOS Apple Silicon | `iSpentIt-<version>-macos-arm64.dmg` |
| Windows x64 | `iSpentIt-<version>-windows-x64-setup.exe` |
| Linux x86-64 | `iSpentIt-<version>-linux-x64-setup.run` |

Any other computer is told, when asked, that no installer is available. A
launch check stays quiet in that case.

## Install

**Install** downloads that file and `SHA256SUMS` from the same release. Both
addresses must be the GitHub release download for that version. The checksum
file has one `hex  filename` line per installer. A missing line, a bad line,
or a different hash stops the install. iSpentIt does not change the installed
app.

The download is checked before iSpentIt quits. Quit then follows the same close
as the normal Quit command, including the questions about accepting
transactions and unsaved edits. Cancelling that close cancels the install.
After the file has closed, a helper waits until iSpentIt has exited.

* **Mac.** The helper opens the disk image, requires the app to be signed by
  `Developer ID Application: Stefan Wessels (G9HR7CMPD5)`, and requires macOS
  to accept it. It runs `/usr/sbin/spctl --assess --type execute` on the
  mounted app. Only exit status 0 allows replacement. Status 3 means macOS
  rejected the app. Any other failure means the check could not finish.
  Both failures leave the installed copy in place and try to reopen it.
  On success the helper replaces the iSpentIt that was running and opens it.
  An app launched from the disk image, or from App Translocation, is not
  replaced. Copy it to the Applications folder and check again from that copy.
* **Windows.** The helper runs the setup program silently. The setup program
  replaces `%LOCALAPPDATA%\Programs\iSpentIt` and opens iSpentIt. An ordinary
  setup still shows its wizard.
* **Linux.** The helper runs `sh iSpentIt-<version>-linux-x64-setup.run
  --no-launch`, then opens `~/.local/opt/iSpentIt/iSpentIt`. The helper is
  outside that folder because the installer removes it.

The checksum confirms the download matches the release. It does not prove the
release was signed by an offline key. macOS still requires the Developer ID
signature above. Windows installers are Authenticode-signed when the package
is built with `--sign`.

Upload `SHA256SUMS` with the installers on every release that should be
installable by an older iSpentIt. `tools/package.py` updates that file for the
installer it just built and leaves the other lines in place.
