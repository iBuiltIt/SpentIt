#include "update_check.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace ispentit {
namespace {

constexpr qint64 kHashChunk = 1024 * 1024;

bool hexDigit(QChar ch) {
    return (ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))
        || (ch >= QLatin1Char('a') && ch <= QLatin1Char('f'))
        || (ch >= QLatin1Char('A') && ch <= QLatin1Char('F'));
}

bool validHex(QStringView text) {
    if (text.size() != 64) return false;
    for (const QChar ch : text) if (!hexDigit(ch)) return false;
    return true;
}

QString canonical(const Version& version) {
    return QString::number(version.major) + QLatin1Char('.') + QString::number(version.minor) + QLatin1Char('.') + QString::number(version.patch);
}

} // namespace

QString Version::text() const { return canonical(*this); }

std::optional<Version> parseVersion(QStringView text) {
    auto body = text.trimmed().toString();
    if (body.startsWith(QLatin1Char('v')) || body.startsWith(QLatin1Char('V'))) body.remove(0, 1);
    const auto parts = body.split(QLatin1Char('.'));
    if (parts.size() != 3) return std::nullopt;
    Version version;
    unsigned* fields[] = {&version.major, &version.minor, &version.patch};
    for (int i = 0; i < 3; ++i) {
        const auto& part = parts.at(i);
        if (part.isEmpty() || (part.size() > 1 && part.startsWith(QLatin1Char('0')))) return std::nullopt;
        bool ok = false;
        const uint value = part.toUInt(&ok);
        if (!ok || QString::number(value) != part || value > 999999u) return std::nullopt;
        *fields[i] = value;
    }
    return version;
}

int compareVersions(const Version& left, const Version& right) {
    const unsigned lefts[] = {left.major, left.minor, left.patch};
    const unsigned rights[] = {right.major, right.minor, right.patch};
    for (int i = 0; i < 3; ++i) {
        if (lefts[i] < rights[i]) return -1;
        if (lefts[i] > rights[i]) return 1;
    }
    return 0;
}

QString installerFileName(QStringView version, QStringView os, QStringView arch) {
    const auto parsed = parseVersion(version);
    if (!parsed) return {};
    const auto number = parsed->text();
    if (os == QLatin1String("macos") && arch == QLatin1String("arm64"))
        return QStringLiteral("iSpentIt-%1-macos-arm64.dmg").arg(number);
    if (os == QLatin1String("windows") && arch == QLatin1String("x64"))
        return QStringLiteral("iSpentIt-%1-windows-x64-setup.exe").arg(number);
    if (os == QLatin1String("linux") && arch == QLatin1String("x64"))
        return QStringLiteral("iSpentIt-%1-linux-x64-setup.run").arg(number);
    return {};
}

QUrl latestReleaseUrl() {
    return QUrl(QStringLiteral("https://api.github.com/repos/iBuiltIt/iSpentIt/releases/latest"));
}

bool allowedDownloadUrl(const QUrl& url, QStringView version, QStringView fileName) {
    if (!url.isValid() || url.scheme() != QLatin1String("https") || !url.userInfo().isEmpty()) return false;
    if (url.hasQuery() || url.hasFragment()) return false;
    if (url.host().compare(QLatin1String("github.com"), Qt::CaseInsensitive) != 0) return false;
    const auto parsed = parseVersion(version);
    if (!parsed || fileName.isEmpty() || fileName.contains(QLatin1Char('/')) || fileName.contains(QLatin1Char('\\'))) return false;
    const auto path = QStringLiteral("/iBuiltIt/iSpentIt/releases/download/v%1/%2").arg(parsed->text(), fileName);
    return url.path() == path;
}

bool allowedRedirectHost(QStringView host) {
    const auto name = host.toString().toLower();
    return name == QLatin1String("github.com")
        || name == QLatin1String("objects.githubusercontent.com")
        || name == QLatin1String("release-assets.githubusercontent.com")
        || name == QLatin1String("github-releases.githubusercontent.com");
}

ParsedRelease parseLatestRelease(const QByteArray& json) {
    ParsedRelease release;
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        release.error = unreadableReleaseMessage();
        return release;
    }
    const auto object = document.object();
    if (!object.contains(QStringLiteral("tag_name"))) {
        release.error = unreadableReleaseMessage();
        return release;
    }
    release.draft = object.value(QStringLiteral("draft")).toBool();
    release.prerelease = object.value(QStringLiteral("prerelease")).toBool();
    const auto parsed = parseVersion(object.value(QStringLiteral("tag_name")).toString());
    if (!parsed) {
        release.error = unreadableReleaseMessage();
        return release;
    }
    release.version = parsed->text();
    const auto assets = object.value(QStringLiteral("assets")).toArray();
    for (const auto& item : assets) {
        const auto asset = item.toObject();
        const auto name = asset.value(QStringLiteral("name")).toString();
        const auto url = asset.value(QStringLiteral("browser_download_url")).toString();
        if (name.isEmpty() || url.isEmpty()) continue;
        release.assets.push_back({name, url});
    }
    return release;
}

namespace {

const ReleaseAsset* findAsset(const ParsedRelease& release, const QString& name) {
    for (const auto& asset : release.assets) if (asset.name == name) return &asset;
    return nullptr;
}

UpdateOfferResult messageOffer(const QString& message) {
    UpdateOfferResult result;
    result.offer = UpdateOffer::Message;
    result.message = message;
    return result;
}

} // namespace

UpdateOfferResult decideUpdate(bool interactive, const Version& current, const ParsedRelease& release, QStringView skippedVersion, QStringView os, QStringView arch) {
    const auto quietOr = [&](UpdateOfferResult shown) {
        return interactive ? shown : UpdateOfferResult{};
    };
    if (!release.error.isEmpty()) return quietOr(messageOffer(release.error));
    if (release.draft || release.prerelease || release.version.isEmpty())
        return quietOr(messageOffer(upToDateMessage()));
    const auto remote = parseVersion(release.version);
    if (!remote) return quietOr(messageOffer(unreadableReleaseMessage()));
    if (compareVersions(*remote, current) <= 0) return quietOr(messageOffer(upToDateMessage()));

    const auto installerName = installerFileName(remote->text(), os, arch);
    if (installerName.isEmpty()) return quietOr(messageOffer(noInstallerMessage()));
    const auto* installer = findAsset(release, installerName);
    if (!installer || !allowedDownloadUrl(QUrl(installer->url), remote->text(), installerName))
        return quietOr(messageOffer(noInstallerMessage()));
    const auto* sums = findAsset(release, QStringLiteral("SHA256SUMS"));
    if (!sums || !allowedDownloadUrl(QUrl(sums->url), remote->text(), QStringLiteral("SHA256SUMS")))
        return quietOr(messageOffer(missingChecksumMessage()));

    const auto skipped = parseVersion(skippedVersion);
    if (!interactive && skipped && compareVersions(*remote, *skipped) <= 0) return {};

    UpdateOfferResult result;
    result.offer = UpdateOffer::Available;
    result.version = remote->text();
    result.installerName = installerName;
    result.installerUrl = installer->url;
    result.checksumUrl = sums->url;
    result.message = QStringLiteral("iSpentIt %1 is available. iSpentIt downloads the installer from GitHub and opens the new version. Your file is not sent.").arg(remote->text());
    return result;
}

ChecksumLookup checksumFor(const QByteArray& sums, const QString& fileName) {
    ChecksumLookup lookup;
    if (fileName.isEmpty()) {
        lookup.error = missingChecksumMessage();
        return lookup;
    }
    bool found = false;
    const auto lines = QString::fromUtf8(sums).split(QLatin1Char('\n'));
    for (QString line : lines) {
        line = line.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) continue;
        const auto parts = line.simplified().split(QLatin1Char(' '));
        if (parts.size() != 2 || !validHex(parts.at(0))) {
            lookup.error = missingChecksumMessage();
            lookup.hex.clear();
            return lookup;
        }
        auto name = parts.at(1);
        if (name.startsWith(QLatin1Char('*'))) name.remove(0, 1);
        if (name != fileName) continue;
        const auto hex = parts.at(0).toLower().toLatin1();
        if (found && lookup.hex != hex) {
            lookup.error = missingChecksumMessage();
            lookup.hex.clear();
            return lookup;
        }
        lookup.hex = hex;
        found = true;
    }
    if (!found) lookup.error = missingChecksumMessage();
    return lookup;
}

HashResult sha256File(const QString& path) {
    HashResult result;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        result.error = checksumMismatchMessage();
        return result;
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!file.atEnd()) {
        const auto chunk = file.read(kHashChunk);
        if (chunk.isEmpty()) {
            result.error = checksumMismatchMessage();
            return result;
        }
        hash.addData(chunk);
    }
    result.hex = hash.result().toHex();
    return result;
}

QString upToDateMessage() { return QStringLiteral("iSpentIt is up to date."); }
QString githubUnreachableMessage() { return QStringLiteral("iSpentIt could not reach GitHub. Try again when you are online."); }
QString downloadFailedMessage() { return QStringLiteral("iSpentIt could not download the update. Try again when you are online."); }
QString unreadableReleaseMessage() { return QStringLiteral("iSpentIt could not read the update information from GitHub."); }
QString noInstallerMessage() { return QStringLiteral("A newer iSpentIt is available, but there is no installer for this computer."); }
QString missingChecksumMessage() { return QStringLiteral("iSpentIt could not read the published checksum. The update was not installed."); }
QString checksumMismatchMessage() { return QStringLiteral("The download does not match the published checksum. iSpentIt did not change the installed app."); }
QString copyToApplicationsMessage() { return QStringLiteral("Copy iSpentIt to the Applications folder, open that copy, and check for updates again."); }
QString couldNotReplaceMessage() { return QStringLiteral("iSpentIt could not replace the installed app. Move it to the Applications folder and try again."); }
QString downloadCancelledMessage() { return QStringLiteral("The download was cancelled."); }
QString couldNotPrepareMessage() { return QStringLiteral("iSpentIt could not prepare the update. The installed app was not changed."); }
QString couldNotStartUpdateMessage() { return QStringLiteral("iSpentIt could not start the update. The installed app was not changed."); }
QString downloadMissingMessage() { return QStringLiteral("iSpentIt could not find the downloaded update. Try again."); }
QString developerIdRequirement() { return QStringLiteral("Developer ID Application: Stefan Wessels (G9HR7CMPD5)"); }

QString helperScript(UpdatePlatform platform) {
    if (platform == UpdatePlatform::macOS) {
        return QStringLiteral(
            "#!/bin/sh\n"
            "set -eu\n"
            "pid=$1\n"
            "dmg=$2\n"
            "dest=$3\n"
            "mount=\n"
            "cleanup() {\n"
            "  if [ -n \"${mount:-}\" ] && [ -d \"$mount\" ]; then\n"
            "    /usr/bin/hdiutil detach \"$mount\" >/dev/null 2>&1 || true\n"
            "    rmdir \"$mount\" >/dev/null 2>&1 || true\n"
            "  fi\n"
            "}\n"
            "trap cleanup EXIT\n"
            "say() {\n"
            "  /usr/bin/osascript -e \"display dialog \\\"iSpentIt could not install the update. $1\\\" buttons {\\\"OK\\\"} default button 1 with title \\\"iSpentIt\\\"\" >/dev/null 2>&1 || true\n"
            "}\n"
            "fail() {\n"
            "  say \"$1\"\n"
            "  if [ -d \"$dest\" ]; then /usr/bin/open \"$dest\" || true; fi\n"
            "  exit 1\n"
            "}\n"
            "while /bin/kill -0 \"$pid\" 2>/dev/null; do\n"
            "  /bin/sleep 0.2\n"
            "done\n"
            "/bin/sleep 0.3\n"
            "mount=$(mktemp -d \"${TMPDIR:-/tmp}/ispentit-update.XXXXXX\") || fail \"iSpentIt could not prepare the update.\"\n"
            "case \"$dest\" in\n"
            "  /Volumes/*|*/AppTranslocation/*)\n"
            "    fail \"Copy iSpentIt to the Applications folder and open that copy.\"\n"
            "    ;;\n"
            "esac\n"
            "/usr/bin/hdiutil attach -nobrowse -readonly -mountpoint \"$mount\" \"$dmg\" >/dev/null || fail \"The downloaded update could not be opened.\"\n"
            "newapp=$mount/iSpentIt.app\n"
            "[ -d \"$newapp\" ] || fail \"The downloaded update does not contain iSpentIt.\"\n"
            "/usr/bin/codesign --verify --strict \"$newapp\" || fail \"The downloaded update is not a signed iSpentIt.\"\n"
            "authority=$(/usr/bin/codesign -dv --verbose=4 \"$newapp\" 2>&1 | /usr/bin/awk -F= '/^Authority=/ { print substr($0, index($0, \"=\")+1); exit }' || true)\n"
            "expected=\"%1\"\n"
            "[ \"$authority\" = \"$expected\" ] || fail \"The downloaded update is not signed by Stefan Wessels.\"\n"
            // spctl(8) reserves status 3 for a completed assessment that denied execution.
            "/usr/sbin/spctl --assess --type execute \"$newapp\" || {\n"
            "  case $? in\n"
            "    3) fail \"macOS rejected this update. Keep using your current version.\" ;;\n"
            "    *) fail \"iSpentIt could not check the update with macOS. Try again later.\" ;;\n"
            "  esac\n"
            "}\n"
            "parent=$(/usr/bin/dirname \"$dest\")\n"
            "staging=$parent/iSpentIt.app.new.$$\n"
            "old=$parent/iSpentIt.app.old.$$\n"
            "rm -rf \"$staging\"\n"
            "/usr/bin/ditto \"$newapp\" \"$staging\" || fail \"iSpentIt could not copy the update.\"\n"
            "/usr/bin/codesign --verify --strict \"$staging\" || { rm -rf \"$staging\"; fail \"The copied update did not stay signed.\"; }\n"
            "if ! mv \"$dest\" \"$old\"; then rm -rf \"$staging\"; fail \"iSpentIt could not move the current app aside.\"; fi\n"
            "if ! mv \"$staging\" \"$dest\"; then mv \"$old\" \"$dest\" || true; rm -rf \"$staging\"; fail \"iSpentIt could not put the update in place.\"; fi\n"
            "rm -rf \"$old\"\n"
            "/usr/bin/xattr -dr com.apple.quarantine \"$dest\" || true\n"
            "rm -f \"$dmg\" || true\n"
            "/usr/bin/open \"$dest\" || fail \"iSpentIt was updated, but it did not open. Open it from the Applications folder.\"\n"
        ).arg(developerIdRequirement());
    }
    if (platform == UpdatePlatform::Windows) {
        return QStringLiteral(
            "@echo off\r\n"
            "setlocal\r\n"
            "set \"PID=%~1\"\r\n"
            "set \"INSTALLER=%~2\"\r\n"
            ":waitloop\r\n"
            "tasklist /FI \"PID eq %PID%\" 2>nul | find \"%PID%\" >nul\r\n"
            "if not errorlevel 1 (\r\n"
            "  ping -n 2 127.0.0.1 >nul\r\n"
            "  goto waitloop\r\n"
            ")\r\n"
            "\"%INSTALLER%\" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP-\r\n"
            "set \"RC=%ERRORLEVEL%\"\r\n"
            "if \"%RC%\"==\"0\" del /f /q \"%INSTALLER%\" >nul 2>&1\r\n"
            "exit /b %RC%\r\n");
    }
    return QStringLiteral(
        "#!/bin/sh\n"
        "set -eu\n"
        "pid=$1\n"
        "installer=$2\n"
        "while kill -0 \"$pid\" 2>/dev/null; do\n"
        "  sleep 0.2\n"
        "done\n"
        "sleep 0.3\n"
        "target=\"${HOME:?}/.local/opt/iSpentIt/iSpentIt\"\n"
        "notify() {\n"
        "  if command -v zenity >/dev/null 2>&1; then zenity --error --title=iSpentIt --text=\"$1\" || true\n"
        "  elif command -v notify-send >/dev/null 2>&1; then notify-send iSpentIt \"$1\" || true\n"
        "  fi\n"
        "}\n"
        "if ! sh \"$installer\" --no-launch; then\n"
        "  notify \"iSpentIt could not install the update. Run the downloaded installer again.\"\n"
        "  if [ -x \"$target\" ]; then \"$target\" >/dev/null 2>&1 & fi\n"
        "  exit 1\n"
        "fi\n"
        "rm -f \"$installer\" || true\n"
        "exec \"$target\"\n");
}

MacLocation classifyMacBundle(QStringView bundlePath) {
    const auto path = QDir::cleanPath(bundlePath.toString());
    if (path.startsWith(QLatin1String("/Volumes/")) || path.contains(QLatin1String("/AppTranslocation/")))
        return MacLocation::FromDiskImage;
    if (!path.endsWith(QLatin1String("/iSpentIt.app")) && path != QLatin1String("/iSpentIt.app"))
        return MacLocation::NotAnApp;
    return MacLocation::Ok;
}

QString macBundlePathFromExecutableDir(QStringView executableDir) {
    QDir dir(executableDir.toString());
    if (!dir.cdUp() || !dir.cdUp()) return {};
    const auto path = dir.absolutePath();
    if (classifyMacBundle(path) == MacLocation::NotAnApp && !path.endsWith(QLatin1String(".app"))) return {};
    if (!path.endsWith(QLatin1String(".app"))) return {};
    return path;
}

} // namespace ispentit
