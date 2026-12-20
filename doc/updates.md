# Update checks

A packaged SpentIt can ask GitHub whether a newer release exists. The
development build does not. `tools/package.py` configures the package with
update checks on.

## Check

The Settings page has **Check for updates**. It starts on. **Check for updates
now** runs even when that choice is off.

A launch check runs after the window is up, and only when the choice is on.
It asks GitHub for the latest release of `iBuiltIt/SpentIt`. Drafts and
pre-releases are ignored. The tag is `v` plus `major.minor.patch`. A network
failure on a launch check stays quiet. **Check for updates now** reports that
SpentIt is up to date, that a version is available, or that GitHub could not
be reached.

The choice and a skipped version are stored with the other app settings. The
open file is not changed. The check does not send the file.

## Offer

When a newer installer exists for this computer, SpentIt shows **Install**,
**Skip this version**, and **Stop checking**.

* **Skip this version** stays quiet until a newer version than the skipped one
  is published. **Check for updates now** still shows that version.
* **Stop checking** turns **Check for updates** off.

The installers SpentIt looks for are:

| Computer | File |
| --- | --- |
| macOS Apple Silicon | `SpentIt-<version>-macos-arm64.dmg` |
| Windows x64 | `SpentIt-<version>-windows-x64-setup.exe` |
| Linux x86-64 | `SpentIt-<version>-linux-x64-setup.run` |

Any other computer is told, when asked, that no installer is available. A
launch check stays quiet in that case.

## Install

**Install** downloads that file and `SHA256SUMS` from the same release. Both
addresses must be the GitHub release download for that version. The checksum
file has one `hex  filename` line per installer. A missing line, a bad line,
or a different hash stops the install. SpentIt does not change the installed
app.

The download is checked before SpentIt quits. Quit then follows the same close
as the normal Quit command, including the questions about accepting
transactions and unsaved edits. Cancelling that close cancels the install.
After the file has closed, a helper waits until SpentIt has exited.

* **Mac.** The helper opens the disk image, requires the app to be signed by
  `Developer ID Application: Stefan Wessels (G9HR7CMPD5)`, and requires macOS
  to accept it. It runs `/usr/sbin/spctl --assess --type execute` on the
  mounted app. Only exit status 0 allows replacement. Status 3 means macOS
  rejected the app. Any other failure means the check could not finish.
  Both failures leave the installed copy in place and try to reopen it.
  On success the helper replaces the SpentIt that was running and opens it.
  An app launched from the disk image, or from App Translocation, is not
  replaced. Copy it to the Applications folder and check again from that copy.
* **Windows.** The helper runs the setup program silently. The setup program
  replaces `%LOCALAPPDATA%\Programs\SpentIt` and opens SpentIt. An ordinary
  setup still shows its wizard.
* **Linux.** The helper runs `sh SpentIt-<version>-linux-x64-setup.run
  --no-launch`, then opens `~/.local/opt/SpentIt/SpentIt`. The helper is
  outside that folder because the installer removes it.

The Mac helper in 1.0.4 and 1.0.5 looks for `spctl` in the wrong directory.
It can report a rejection without running the check. To upgrade from either
version, quit SpentIt, download the Mac disk image from
[GitHub Releases](https://github.com/iBuiltIt/SpentIt/releases), and copy
SpentIt to Applications. Open that copy. Versions starting with 1.0.6 use
the corrected path for subsequent updates.

The checksum confirms the download matches the release. It does not prove the
release was signed by an offline key. macOS still requires the Developer ID
signature above. Windows installers are Authenticode-signed when the package
is built with `--sign`.

Upload `SHA256SUMS` with the installers on every release that should be
installable by an older SpentIt. `tools/package.py` updates that file for the
installer it just built and leaves the other lines in place.
