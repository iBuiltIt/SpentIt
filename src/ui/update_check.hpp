#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringView>
#include <QUrl>
#include <optional>

namespace ispentit {

struct Version {
    unsigned major = 0;
    unsigned minor = 0;
    unsigned patch = 0;
    QString text() const;
    bool operator==(const Version& other) const { return major == other.major && minor == other.minor && patch == other.patch; }
};

// major.minor.patch, with an optional leading v. Anything else is refused.
std::optional<Version> parseVersion(QStringView text);
int compareVersions(const Version& left, const Version& right);

struct ReleaseAsset {
    QString name;
    QString url;
};

struct ParsedRelease {
    QString error;
    bool draft = false;
    bool prerelease = false;
    QString version;
    QList<ReleaseAsset> assets;
};

ParsedRelease parseLatestRelease(const QByteArray& json);

enum class UpdateOffer { Quiet, UpToDate, Available, Message };

struct UpdateOfferResult {
    UpdateOffer offer = UpdateOffer::Quiet;
    QString version;
    QString message;
    QString installerName;
    QString installerUrl;
    QString checksumUrl;
};

// interactive is Check for updates now. A launch check leaves Quiet when
// there is nothing to ask the user.
UpdateOfferResult decideUpdate(bool interactive, const Version& current, const ParsedRelease& release, QStringView skippedVersion, QStringView os, QStringView arch);

QString installerFileName(QStringView version, QStringView os, QStringView arch);
QUrl latestReleaseUrl();
bool allowedDownloadUrl(const QUrl& url, QStringView version, QStringView fileName);
bool allowedRedirectHost(QStringView host);

struct ChecksumLookup {
    QByteArray hex;
    QString error;
};

// SHA256SUMS lines are "hex  filename". A bad line fails the whole file.
ChecksumLookup checksumFor(const QByteArray& sums, const QString& fileName);

struct HashResult {
    QByteArray hex;
    QString error;
};

HashResult sha256File(const QString& path);

QString upToDateMessage();
QString githubUnreachableMessage();
QString downloadFailedMessage();
QString unreadableReleaseMessage();
QString noInstallerMessage();
QString missingChecksumMessage();
QString checksumMismatchMessage();
QString copyToApplicationsMessage();
QString couldNotReplaceMessage();
QString downloadCancelledMessage();
QString couldNotPrepareMessage();
QString couldNotStartUpdateMessage();
QString downloadMissingMessage();
QString developerIdRequirement();

enum class UpdatePlatform { macOS, Windows, Linux };
QString helperScript(UpdatePlatform platform);

enum class MacLocation { Ok, FromDiskImage, NotAnApp };
MacLocation classifyMacBundle(QStringView bundlePath);
QString macBundlePathFromExecutableDir(QStringView executableDir);

} // namespace ispentit
