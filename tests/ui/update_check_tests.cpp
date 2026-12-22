#include "update_check.hpp"
#include "update_controller.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

#include <cstdlib>

using namespace ispentit;

namespace {

ParsedRelease releaseWith(const QString& version, const QList<ReleaseAsset>& assets, bool prerelease = false) {
    ParsedRelease release;
    release.version = version;
    release.prerelease = prerelease;
    release.assets = assets;
    return release;
}

ReleaseAsset asset(const QString& name, const QString& version) {
    return {name, QStringLiteral("https://github.com/iBuiltIt/iSpentIt/releases/download/v%1/%2").arg(version, name)};
}

QByteArray sampleRelease(const QString& tag, const QString& version, bool prerelease = false) {
    const auto dmg = QStringLiteral("iSpentIt-%1-macos-arm64.dmg").arg(version);
    const auto exe = QStringLiteral("iSpentIt-%1-windows-x64-setup.exe").arg(version);
    const auto run = QStringLiteral("iSpentIt-%1-linux-x64-setup.run").arg(version);
    return QStringLiteral(
        R"({"tag_name":"%1","draft":false,"prerelease":%2,"assets":[)"
        R"({"name":"%3","browser_download_url":"https://github.com/iBuiltIt/iSpentIt/releases/download/v%4/%3"},)"
        R"({"name":"%5","browser_download_url":"https://github.com/iBuiltIt/iSpentIt/releases/download/v%4/%5"},)"
        R"({"name":"%6","browser_download_url":"https://github.com/iBuiltIt/iSpentIt/releases/download/v%4/%6"},)"
        R"({"name":"SHA256SUMS","browser_download_url":"https://github.com/iBuiltIt/iSpentIt/releases/download/v%4/SHA256SUMS"}]})"
    ).arg(tag, prerelease ? QStringLiteral("true") : QStringLiteral("false"), dmg, version, exe, run).toUtf8();
}

} // namespace

class UpdateCheckTests : public QObject {
    Q_OBJECT
private slots:
    void configuredUpdatePolicy();
    void versionsCompareNumerically();
    void releaseJsonSelectsTheMatchingInstaller();
    void skipHidesTheLaunchPromptOnly();
    void missingPiecesStayQuietUntilAsked();
    void checksumFileMustMatchTheInstaller();
    void downloadAddressesStayOnTheRelease();
    void helpersWaitForISpentItToQuit();
    void macAssessmentOutcomes();
    void shellHelpersParse();
    void macBundleMustBeARealCopy();
    void fileHashMatchesKnownBytes();
};

void UpdateCheckTests::configuredUpdatePolicy() {
    UpdateController controller;
#ifdef EXPECT_GITHUB_UPDATES
    QVERIFY(controller.available());
#else
    QVERIFY(!controller.available());
    controller.setCheckEnabled(true);
    controller.checkAutomatically();
    controller.checkNow();
    controller.install();
    QVERIFY(!controller.checkEnabled());
    QVERIFY(!controller.busy());
    QVERIFY(!controller.downloading());
    QVERIFY(controller.message().isEmpty());
    QVERIFY(!controller.handOff());
#endif
}

void UpdateCheckTests::versionsCompareNumerically() {
    const auto current = parseVersion(QStringLiteral("1.0.3"));
    const auto newer = parseVersion(QStringLiteral("v1.0.10"));
    const auto same = parseVersion(QStringLiteral("V1.0.3"));
    QVERIFY(current && newer && same);
    QCOMPARE(current->text(), QStringLiteral("1.0.3"));
    QVERIFY(compareVersions(*newer, *current) > 0);
    QCOMPARE(compareVersions(*same, *current), 0);
    QVERIFY(!parseVersion(QStringLiteral("1.0")));
    QVERIFY(!parseVersion(QStringLiteral("1.0.3-beta")));
    QVERIFY(!parseVersion(QStringLiteral("1.0.03")));
    QVERIFY(!parseVersion(QStringLiteral("01.0.3")));
    QVERIFY(!parseVersion(QString()));
}

void UpdateCheckTests::releaseJsonSelectsTheMatchingInstaller() {
    const auto parsed = parseLatestRelease(sampleRelease(QStringLiteral("v1.0.8"), QStringLiteral("1.0.8")));
    QCOMPARE(parsed.error, QString());
    QCOMPARE(parsed.version, QStringLiteral("1.0.8"));
    const auto current = *parseVersion(QStringLiteral("1.0.7"));
    const auto mac = decideUpdate(true, current, parsed, {}, QStringLiteral("macos"), QStringLiteral("arm64"));
    QCOMPARE(mac.offer, UpdateOffer::Available);
    QCOMPARE(mac.installerName, QStringLiteral("iSpentIt-1.0.8-macos-arm64.dmg"));
    QVERIFY(mac.message.contains(QStringLiteral("1.0.8")));
    QVERIFY(mac.message.contains(QStringLiteral("Your file is not sent")));
    const auto windows = decideUpdate(false, current, parsed, {}, QStringLiteral("windows"), QStringLiteral("x64"));
    QCOMPARE(windows.offer, UpdateOffer::Available);
    QCOMPARE(windows.installerName, QStringLiteral("iSpentIt-1.0.8-windows-x64-setup.exe"));
    const auto linux = decideUpdate(false, current, parsed, {}, QStringLiteral("linux"), QStringLiteral("x64"));
    QCOMPARE(linux.installerName, QStringLiteral("iSpentIt-1.0.8-linux-x64-setup.run"));
    const auto other = decideUpdate(true, current, parsed, {}, QStringLiteral("linux"), QStringLiteral("arm64"));
    QCOMPARE(other.offer, UpdateOffer::Message);
    QCOMPARE(other.message, noInstallerMessage());
    QCOMPARE(decideUpdate(false, current, parsed, {}, QStringLiteral("linux"), QStringLiteral("arm64")).offer, UpdateOffer::Quiet);
}

void UpdateCheckTests::skipHidesTheLaunchPromptOnly() {
    const auto parsed = parseLatestRelease(sampleRelease(QStringLiteral("v1.0.4"), QStringLiteral("1.0.4")));
    const auto current = *parseVersion(QStringLiteral("1.0.3"));
    const auto skipped = decideUpdate(false, current, parsed, QStringLiteral("1.0.4"), QStringLiteral("macos"), QStringLiteral("arm64"));
    QCOMPARE(skipped.offer, UpdateOffer::Quiet);
    const auto asked = decideUpdate(true, current, parsed, QStringLiteral("v1.0.4"), QStringLiteral("macos"), QStringLiteral("arm64"));
    QCOMPARE(asked.offer, UpdateOffer::Available);
    const auto later = parseLatestRelease(sampleRelease(QStringLiteral("v1.0.5"), QStringLiteral("1.0.5")));
    const auto next = decideUpdate(false, current, later, QStringLiteral("1.0.4"), QStringLiteral("macos"), QStringLiteral("arm64"));
    QCOMPARE(next.offer, UpdateOffer::Available);
    QCOMPARE(next.version, QStringLiteral("1.0.5"));
    const auto same = decideUpdate(true, *parseVersion(QStringLiteral("1.0.4")), parsed, {}, QStringLiteral("macos"), QStringLiteral("arm64"));
    QCOMPARE(same.offer, UpdateOffer::Message);
    QCOMPARE(same.message, upToDateMessage());
    QCOMPARE(decideUpdate(false, *parseVersion(QStringLiteral("1.0.4")), parsed, {}, QStringLiteral("macos"), QStringLiteral("arm64")).offer, UpdateOffer::Quiet);
}

void UpdateCheckTests::missingPiecesStayQuietUntilAsked() {
    const auto current = *parseVersion(QStringLiteral("1.0.3"));
    const auto prerelease = parseLatestRelease(sampleRelease(QStringLiteral("v1.0.4"), QStringLiteral("1.0.4"), true));
    QCOMPARE(decideUpdate(true, current, prerelease, {}, QStringLiteral("macos"), QStringLiteral("arm64")).message, upToDateMessage());
    QCOMPARE(decideUpdate(false, current, prerelease, {}, QStringLiteral("macos"), QStringLiteral("arm64")).offer, UpdateOffer::Quiet);

    auto broken = parseLatestRelease(QByteArrayLiteral("{"));
    QVERIFY(!broken.error.isEmpty());
    QCOMPARE(decideUpdate(true, current, broken, {}, QStringLiteral("macos"), QStringLiteral("arm64")).message, unreadableReleaseMessage());
    QCOMPARE(decideUpdate(false, current, broken, {}, QStringLiteral("macos"), QStringLiteral("arm64")).offer, UpdateOffer::Quiet);

    auto draft = parseLatestRelease(sampleRelease(QStringLiteral("v1.0.4"), QStringLiteral("1.0.4")));
    draft.draft = true;
    QCOMPARE(decideUpdate(true, current, draft, {}, QStringLiteral("macos"), QStringLiteral("arm64")).message, upToDateMessage());

    auto noSums = releaseWith(QStringLiteral("1.0.4"), {asset(QStringLiteral("iSpentIt-1.0.4-macos-arm64.dmg"), QStringLiteral("1.0.4"))});
    QCOMPARE(decideUpdate(true, current, noSums, {}, QStringLiteral("macos"), QStringLiteral("arm64")).message, missingChecksumMessage());
    QCOMPARE(decideUpdate(false, current, noSums, {}, QStringLiteral("macos"), QStringLiteral("arm64")).offer, UpdateOffer::Quiet);

    auto badUrl = noSums;
    badUrl.assets.push_back({QStringLiteral("SHA256SUMS"), QStringLiteral("https://example.com/SHA256SUMS")});
    QCOMPARE(decideUpdate(true, current, badUrl, {}, QStringLiteral("macos"), QStringLiteral("arm64")).message, missingChecksumMessage());

    QCOMPARE(parseLatestRelease(QByteArrayLiteral("{\"message\":\"Not Found\"}")).error, unreadableReleaseMessage());
    QVERIFY(installerFileName(QStringLiteral("1.0.4"), QStringLiteral("macos"), QStringLiteral("x64")).isEmpty());
}

void UpdateCheckTests::checksumFileMustMatchTheInstaller() {
    const auto name = QStringLiteral("iSpentIt-1.0.4-macos-arm64.dmg");
    const auto hex = QByteArrayLiteral("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    const auto other = QByteArray(64, 'a');
    const auto sums = hex + QByteArrayLiteral("  ") + name.toUtf8() + QByteArrayLiteral("\n# note\n") + other + QByteArrayLiteral("  other.exe\n");
    const auto found = checksumFor(sums, name);
    QCOMPARE(found.error, QString());
    QCOMPARE(found.hex, hex);
    const auto starred = checksumFor(hex + QByteArrayLiteral(" *") + name.toUtf8() + '\n', name);
    QCOMPARE(starred.hex, hex);
    QVERIFY(!checksumFor(sums, QStringLiteral("missing.dmg")).error.isEmpty());
    QVERIFY(!checksumFor(hex + QByteArrayLiteral("  ") + name.toUtf8() + '\n' + hex.left(8) + QByteArrayLiteral("  bad\n"), name).error.isEmpty());
    const auto conflicting = QByteArrayLiteral("ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff");
    QVERIFY(!checksumFor(hex + QByteArrayLiteral("  ") + name.toUtf8() + '\n' + conflicting + QByteArrayLiteral("  ") + name.toUtf8() + '\n', name).error.isEmpty());
}

void UpdateCheckTests::downloadAddressesStayOnTheRelease() {
    const auto version = QStringLiteral("1.0.4");
    const auto name = QStringLiteral("iSpentIt-1.0.4-macos-arm64.dmg");
    QVERIFY(allowedDownloadUrl(QUrl(QStringLiteral("https://github.com/iBuiltIt/iSpentIt/releases/download/v1.0.4/") + name), version, name));
    QVERIFY(!allowedDownloadUrl(QUrl(QStringLiteral("http://github.com/iBuiltIt/iSpentIt/releases/download/v1.0.4/") + name), version, name));
    QVERIFY(!allowedDownloadUrl(QUrl(QStringLiteral("https://github.com/iBuiltIt/iSpentIt/releases/download/v1.0.4/") + name + QStringLiteral("?raw=1")), version, name));
    QVERIFY(!allowedDownloadUrl(QUrl(QStringLiteral("https://example.com/iSpentIt-1.0.4-macos-arm64.dmg")), version, name));
    QVERIFY(!allowedDownloadUrl(QUrl(QStringLiteral("https://github.com/other/iSpentIt/releases/download/v1.0.4/") + name), version, name));
    QVERIFY(allowedRedirectHost(QStringLiteral("release-assets.githubusercontent.com")));
    QVERIFY(allowedRedirectHost(QStringLiteral("objects.githubusercontent.com")));
    QVERIFY(!allowedRedirectHost(QStringLiteral("example.com")));
    QCOMPARE(latestReleaseUrl(), QUrl(QStringLiteral("https://api.github.com/repos/iBuiltIt/iSpentIt/releases/latest")));
}

void UpdateCheckTests::helpersWaitForISpentItToQuit() {
    const auto mac = helperScript(UpdatePlatform::macOS);
    QVERIFY(mac.contains(QStringLiteral("kill -0")));
    QVERIFY(mac.contains(developerIdRequirement()));
    QVERIFY(mac.contains(QStringLiteral("codesign --verify --strict")));
    QVERIFY(mac.contains(QStringLiteral("/usr/sbin/spctl --assess --type execute \"$newapp\"")));
#ifdef Q_OS_MACOS
    QVERIFY(QFileInfo(QStringLiteral("/usr/sbin/spctl")).isExecutable());
#endif
    QVERIFY(mac.contains(QStringLiteral("/usr/bin/hdiutil attach")));
    QVERIFY(!mac.contains(QStringLiteral("--no-launch")));
    const auto windows = helperScript(UpdatePlatform::Windows);
    QVERIFY(windows.contains(QStringLiteral("\r\n")));
    QVERIFY(windows.contains(QStringLiteral("tasklist")));
    QVERIFY(windows.contains(QStringLiteral("/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP-")));
    const auto linux = helperScript(UpdatePlatform::Linux);
    QVERIFY(linux.contains(QStringLiteral("kill -0")));
    QVERIFY(linux.contains(QStringLiteral("sh \"$installer\" --no-launch")));
    QVERIFY(linux.contains(QStringLiteral("/.local/opt/iSpentIt/iSpentIt")));
}

void UpdateCheckTests::macAssessmentOutcomes() {
#ifdef Q_OS_UNIX
    // Exercise the generated shell branch without mounting an image or replacing an app.
    const auto mac = helperScript(UpdatePlatform::macOS);
    const auto start = mac.indexOf(QStringLiteral("/usr/sbin/spctl "));
    const auto end = mac.indexOf(QStringLiteral("parent=$("));
    QVERIFY(start >= 0 && end > start);
    auto check = mac.mid(start, end - start);
    check.replace(QStringLiteral("/usr/sbin/spctl"), QStringLiteral("assess"));
    const auto script = QStringLiteral(
        "set -eu\n"
        "newapp='Test Folder/iSpentIt.app'\n"
        "assess() { return \"$result\"; }\n"
        "fail() { echo \"$1\"; exit 1; }\n"
        "result=$1\n") + check + QStringLiteral("echo proceed\n");
    for (int result : {0, 1, 2, 3, 4, 126, 127}) {
        QProcess process;
        process.start(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), script, QStringLiteral("test"), QString::number(result)});
        QVERIFY(process.waitForFinished());
        QCOMPARE(process.exitStatus(), QProcess::NormalExit);
        QCOMPARE(process.exitCode(), result == 0 ? 0 : 1);
        const auto output = process.readAllStandardOutput().trimmed();
        if (result == 0) QCOMPARE(output, QByteArray("proceed"));
        else if (result == 3) QVERIFY(output.startsWith("macOS rejected"));
        else QVERIFY(output.startsWith("iSpentIt could not check"));
    }
#endif
}

void UpdateCheckTests::shellHelpersParse() {
    const auto platforms = {UpdatePlatform::macOS, UpdatePlatform::Linux};
    for (const auto platform : platforms) {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath(QStringLiteral("helper.sh"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        const auto script = helperScript(platform).toUtf8();
        QCOMPARE(file.write(script), static_cast<qint64>(script.size()));
        file.close();
        const auto command = QStringLiteral("/bin/sh -n '%1'").arg(path);
        QCOMPARE(std::system(command.toLocal8Bit().constData()), 0);
    }
}

void UpdateCheckTests::macBundleMustBeARealCopy() {
    QCOMPARE(classifyMacBundle(QStringLiteral("/Applications/iSpentIt.app")), MacLocation::Ok);
    QCOMPARE(classifyMacBundle(QStringLiteral("/Users/me/Applications/iSpentIt.app")), MacLocation::Ok);
    QCOMPARE(classifyMacBundle(QStringLiteral("/Volumes/iSpentIt 1.0.4/iSpentIt.app")), MacLocation::FromDiskImage);
    QCOMPARE(classifyMacBundle(QStringLiteral("/private/var/folders/ab/AppTranslocation/x/d/iSpentIt.app")), MacLocation::FromDiskImage);
    QCOMPARE(classifyMacBundle(QStringLiteral("/tmp/iSpentIt")), MacLocation::NotAnApp);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto app = dir.filePath(QStringLiteral("iSpentIt.app"));
    const auto executableDir = app + QStringLiteral("/Contents/MacOS");
    QVERIFY(QDir().mkpath(executableDir));
    QCOMPARE(macBundlePathFromExecutableDir(executableDir), app);
    QVERIFY(macBundlePathFromExecutableDir(QStringLiteral("/tmp/build")).isEmpty());
}

void UpdateCheckTests::fileHashMatchesKnownBytes() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath(QStringLiteral("payload.bin"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("ispentit"), 8);
    file.close();
    const auto hash = sha256File(path);
    QCOMPARE(hash.error, QString());
    QCOMPARE(hash.hex, QByteArrayLiteral("021d17222652db6d59ee1ed4f1cfc60e2aed51d6caba6f2dad54849a5672785e"));
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    UpdateCheckTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "update_check_tests.moc"
