#include "update_controller.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QSettings>
#include <QSysInfo>
#include <QtConcurrent>
#include <QFutureWatcher>

namespace {
constexpr qint64 kMaxRelease = 2 * 1024 * 1024;
constexpr qint64 kMaxSums = 64 * 1024;
constexpr qint64 kMaxInstaller = 250LL * 1024 * 1024;

QString currentOs() {
#if defined(Q_OS_MACOS)
    return QStringLiteral("macos");
#elif defined(Q_OS_WIN)
    return QStringLiteral("windows");
#elif defined(Q_OS_LINUX)
    return QStringLiteral("linux");
#else
    return {};
#endif
}

QString currentArch() {
    const auto arch = QSysInfo::currentCpuArchitecture();
    if (arch == QLatin1String("arm64")) return QStringLiteral("arm64");
    if (arch == QLatin1String("x86_64")) return QStringLiteral("x64");
    return arch;
}

ispentit::UpdatePlatform currentPlatform() {
#if defined(Q_OS_MACOS)
    return ispentit::UpdatePlatform::macOS;
#elif defined(Q_OS_WIN)
    return ispentit::UpdatePlatform::Windows;
#else
    return ispentit::UpdatePlatform::Linux;
#endif
}
}

UpdateController::UpdateController(QObject* parent) : QObject(parent) {
    const auto arguments = QCoreApplication::arguments();
    smoke_ = arguments.contains(QStringLiteral("--smoke")) || arguments.contains(QStringLiteral("--smoke-create"));
    checkEnabled_ = QSettings().value(QStringLiteral("updates/check"), true).toBool();
    network_ = new QNetworkAccessManager(this);
}

UpdateController::~UpdateController() {
    const auto children = findChildren<QObject*>();
    for (auto* child : children) child->disconnect(this);
    reply_ = nullptr;
    resetTransfer();
}

bool UpdateController::available() const {
#ifdef ISPENTIT_UPDATES
    return true;
#else
    return false;
#endif
}

bool UpdateController::saveChoice(const QString& key, const QVariant& value) {
    QSettings settings;
    settings.setValue(key, value);
    settings.sync();
    if (settings.status() == QSettings::NoError) return true;
    fail(QStringLiteral("iSpentIt could not save that choice. Check that Settings is writable and try again."), true);
    return false;
}

void UpdateController::setCheckEnabled(bool enabled) {
    if (checkEnabled_ == enabled) return;
    if (!saveChoice(QStringLiteral("updates/check"), enabled)) {
        emit checkEnabledChanged();
        return;
    }
    checkEnabled_ = enabled;
    emit checkEnabledChanged();
}

void UpdateController::checkAutomatically() { beginCheck(false); }

void UpdateController::checkNow() { beginCheck(true); }

void UpdateController::beginCheck(bool interactive) {
    if (!available() || busy_) return;
    if (!interactive && (!checkEnabled_ || smoke_)) return;
    const auto current = ispentit::parseVersion(QCoreApplication::applicationVersion());
    if (!current) {
        if (interactive) fail(ispentit::unreadableReleaseMessage(), true);
        return;
    }
    interactive_ = interactive;
    verified_ = false;
    installerPath_.clear();
    remoteVersion_.clear();
    message_.clear();
    detail_.clear();
    resultKind_.clear();
    busy_ = true;
    progress_ = 0;
    const auto generation = ++generation_;
    emit changed();

    QNetworkRequest request(ispentit::latestReleaseUrl());
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("iSpentIt/") + current->text());
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setTransferTimeout(20000);
    auto* reply = network_->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation] {
        if (generation != generation_) {
            reply->deleteLater();
            return;
        }
        finishCheck(reply);
    });
}

void UpdateController::finishCheck(QNetworkReply* reply) {
    reply->deleteLater();
    busy_ = false;
    const auto failCheck = [this](const QString& text) {
        if (interactive_) fail(text, true);
        else emit changed();
    };
    if (reply->error() != QNetworkReply::NoError) {
        failCheck(ispentit::githubUnreachableMessage());
        return;
    }
    const auto body = reply->readAll();
    if (static_cast<qint64>(body.size()) > kMaxRelease) {
        failCheck(ispentit::unreadableReleaseMessage());
        return;
    }
    const auto release = ispentit::parseLatestRelease(body);
    const auto current = ispentit::parseVersion(QCoreApplication::applicationVersion());
    if (!current) {
        failCheck(ispentit::unreadableReleaseMessage());
        return;
    }
    const auto skipped = QSettings().value(QStringLiteral("updates/skip")).toString();
    applyOffer(ispentit::decideUpdate(interactive_, *current, release, skipped, currentOs(), currentArch()));
}

void UpdateController::applyOffer(const ispentit::UpdateOfferResult& offer) {
    installerName_ = offer.installerName;
    installerUrl_ = offer.installerUrl;
    checksumUrl_ = offer.checksumUrl;
    remoteVersion_ = offer.version;
    message_ = offer.message;
    if (offer.offer == ispentit::UpdateOffer::Quiet) {
        resultKind_.clear();
        emit changed();
        return;
    }
    resultKind_ = offer.offer == ispentit::UpdateOffer::Available ? QStringLiteral("update") : QStringLiteral("message");
    emit changed();
    emit announced();
}

void UpdateController::fail(const QString& text, bool announce) {
    busy_ = false;
    downloading_ = false;
    progress_ = 0;
    detail_.clear();
    message_ = text;
    resultKind_ = announce ? QStringLiteral("message") : QString();
    emit changed();
    if (announce) emit announced();
}

void UpdateController::resetTransfer() {
    if (downloadFile_) {
        const auto name = downloadFile_->fileName();
        downloadFile_->close();
        delete downloadFile_;
        downloadFile_ = nullptr;
        QFile::remove(name);
    }
    downloadBytes_ = 0;
    downloadLimit_ = 0;
}

bool UpdateController::macLocationAllowsInstall() {
#ifndef Q_OS_MACOS
    return true;
#else
    const auto bundle = ispentit::macBundlePathFromExecutableDir(QCoreApplication::applicationDirPath());
    const auto location = ispentit::classifyMacBundle(bundle);
    if (location != ispentit::MacLocation::Ok) {
        fail(ispentit::copyToApplicationsMessage(), false);
        return false;
    }
    const QFileInfo app(bundle);
    const QFileInfo parent(app.dir().absolutePath());
    if (!app.isDir() || !parent.isWritable()) {
        fail(ispentit::couldNotReplaceMessage(), false);
        return false;
    }
    return true;
#endif
}

QString UpdateController::updateDirectory() const {
    const auto root = QDir(QDir::tempPath()).filePath(QStringLiteral("iSpentIt-update"));
    QDir().mkpath(root);
    return root;
}

void UpdateController::install() {
    if (!available() || busy_ || remoteVersion_.isEmpty() || installerUrl_.isEmpty() || checksumUrl_.isEmpty()) return;
    if (!macLocationAllowsInstall()) return;
    verified_ = false;
    installerPath_.clear();
    message_.clear();
    expectedHex_.clear();
    stopReason_.clear();
    busy_ = true;
    detail_ = QStringLiteral("Downloading iSpentIt %1…").arg(remoteVersion_);
    emit changed();
    const auto sumsName = QStringLiteral("SHA256SUMS");
    startDownload(QUrl(checksumUrl_), sumsName, kMaxSums);
}

void UpdateController::startDownload(const QUrl& url, const QString& fileName, qint64 maxBytes) {
    const auto version = remoteVersion_;
    if (!ispentit::allowedDownloadUrl(url, version, fileName)) {
        resetTransfer();
        fail(ispentit::downloadFailedMessage(), false);
        return;
    }
    const auto directory = updateDirectory();
    if (directory.isEmpty()) {
        fail(ispentit::couldNotPrepareMessage(), false);
        return;
    }
    const auto partial = QDir(directory).filePath(fileName + QStringLiteral(".partial"));
    QFile::remove(partial);
    QFile::remove(QDir(directory).filePath(fileName));
    downloadFile_ = new QFile(partial);
    if (!downloadFile_->open(QIODevice::WriteOnly)) {
        resetTransfer();
        fail(ispentit::couldNotPrepareMessage(), false);
        return;
    }
    downloadBytes_ = 0;
    downloadLimit_ = maxBytes;
    downloading_ = fileName != QLatin1String("SHA256SUMS");
    progress_ = downloading_ ? 0 : -1;
    QNetworkRequest request(url);
    const auto current = ispentit::parseVersion(QCoreApplication::applicationVersion());
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("iSpentIt/") + (current ? current->text() : QStringLiteral("0")));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setMaximumRedirectsAllowed(5);
    request.setTransferTimeout(60000);
    reply_ = network_->get(request);
    const auto generation = generation_;
    connect(reply_, &QNetworkReply::redirected, this, [this, reply = reply_](const QUrl& target) {
        if (!ispentit::allowedRedirectHost(target.host()) || target.scheme() != QLatin1String("https")) {
            stopReason_ = ispentit::downloadFailedMessage();
            reply->abort();
        }
    });
    connect(reply_, &QNetworkReply::metaDataChanged, this, [this, reply = reply_] {
        const auto length = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
        if (length > downloadLimit_) {
            stopReason_ = ispentit::couldNotPrepareMessage();
            reply->abort();
        }
    });
    connect(reply_, &QNetworkReply::readyRead, this, [this, reply = reply_] {
        if (!downloadFile_) return;
        const auto bytes = reply->readAll();
        downloadBytes_ += static_cast<qint64>(bytes.size());
        if (downloadBytes_ > downloadLimit_) {
            stopReason_ = ispentit::couldNotPrepareMessage();
            reply->abort();
            return;
        }
        if (downloadFile_->write(bytes) != bytes.size()) {
            stopReason_ = ispentit::couldNotPrepareMessage();
            reply->abort();
        }
    });
    connect(reply_, &QNetworkReply::downloadProgress, this, [this, generation](qint64 received, qint64 total) {
        if (generation != generation_ || !downloading_) return;
        progress_ = total > 0 ? static_cast<qreal>(received) / static_cast<qreal>(total) : -1;
        emit changed();
    });
    connect(reply_, &QNetworkReply::finished, this, [this, generation] {
        if (generation != generation_) return;
        finishDownload();
    });
    emit changed();
}

void UpdateController::finishDownload() {
    auto* reply = reply_;
    reply_ = nullptr;
    const auto error = reply ? reply->error() : QNetworkReply::UnknownNetworkError;
    const auto partial = downloadFile_ ? downloadFile_->fileName() : QString();
    if (downloadFile_) {
        downloadFile_->close();
        delete downloadFile_;
        downloadFile_ = nullptr;
    }
    if (reply) reply->deleteLater();
    downloading_ = false;
    if (error != QNetworkReply::NoError || partial.isEmpty()) {
        QFile::remove(partial);
        const auto cancelled = error == QNetworkReply::OperationCanceledError && stopReason_.isEmpty();
        fail(cancelled ? ispentit::downloadCancelledMessage() : (stopReason_.isEmpty() ? ispentit::downloadFailedMessage() : stopReason_), false);
        stopReason_.clear();
        return;
    }
    const auto finalName = partial.chopped(QStringLiteral(".partial").size());
    QFile::remove(finalName);
    if (!QFile::rename(partial, finalName)) {
        QFile::remove(partial);
        fail(ispentit::couldNotPrepareMessage(), false);
        return;
    }
    if (finalName.endsWith(QLatin1String("SHA256SUMS"))) {
        QFile sums(finalName);
        if (!sums.open(QIODevice::ReadOnly)) {
            fail(ispentit::missingChecksumMessage(), false);
            return;
        }
        const auto body = sums.read(kMaxSums + 1);
        sums.close();
        QFile::remove(finalName);
        if (static_cast<qint64>(body.size()) > kMaxSums) {
            fail(ispentit::missingChecksumMessage(), false);
            return;
        }
        const auto lookup = ispentit::checksumFor(body, installerName_);
        if (!lookup.error.isEmpty() || lookup.hex.isEmpty()) {
            fail(lookup.error.isEmpty() ? ispentit::missingChecksumMessage() : lookup.error, false);
            return;
        }
        expectedHex_ = QString::fromLatin1(lookup.hex);
        detail_ = QStringLiteral("Downloading iSpentIt %1…").arg(remoteVersion_);
        startDownload(QUrl(installerUrl_), installerName_, kMaxInstaller);
        return;
    }
    const auto generation = generation_;
    const auto expected = expectedHex_;
    detail_ = QStringLiteral("Checking the downloaded installer…");
    progress_ = -1;
    emit changed();
    auto* watcher = new QFutureWatcher<ispentit::HashResult>(this);
    connect(watcher, &QFutureWatcher<ispentit::HashResult>::finished, this, [this, watcher, generation, finalName, expected] {
        const auto result = watcher->result();
        watcher->deleteLater();
        if (generation != generation_) return;
        if (!result.error.isEmpty() || QString::fromLatin1(result.hex).compare(expected, Qt::CaseInsensitive) != 0) {
            QFile::remove(finalName);
            fail(ispentit::checksumMismatchMessage(), false);
            return;
        }
        installerPath_ = finalName;
        verified_ = true;
        busy_ = false;
        downloading_ = false;
        detail_.clear();
        progress_ = 1;
        emit changed();
        emit installPrepared();
    });
    watcher->setFuture(QtConcurrent::run([finalName] { return ispentit::sha256File(finalName); }));
}

void UpdateController::cancelDownload() {
    if (!reply_) return;
    stopReason_.clear();
    reply_->abort();
}

void UpdateController::skipThisVersion() {
    if (remoteVersion_.isEmpty()) return;
    cancelDownload();
    if (!saveChoice(QStringLiteral("updates/skip"), remoteVersion_)) return;
}

void UpdateController::stopChecking() {
    cancelDownload();
    setCheckEnabled(false);
}

bool UpdateController::handOff() {
    if (!verified_ || installerPath_.isEmpty() || !QFileInfo::exists(installerPath_)) {
        message_ = ispentit::downloadMissingMessage();
        emit changed();
        return false;
    }
#ifdef Q_OS_MACOS
    if (!macLocationAllowsInstall()) return false;
    const auto bundle = ispentit::macBundlePathFromExecutableDir(QCoreApplication::applicationDirPath());
#endif
    const auto directory = QFileInfo(installerPath_).absolutePath();
    const auto scriptName = currentPlatform() == ispentit::UpdatePlatform::Windows
        ? QStringLiteral("ispentit-update.cmd")
        : QStringLiteral("ispentit-update.sh");
    const auto scriptPath = QDir(directory).filePath(scriptName);
    QFile script(scriptPath);
    if (!script.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        message_ = ispentit::couldNotPrepareMessage();
        emit changed();
        return false;
    }
    const auto body = ispentit::helperScript(currentPlatform()).toUtf8();
    if (script.write(body) != static_cast<qint64>(body.size())) {
        script.close();
        message_ = ispentit::couldNotPrepareMessage();
        emit changed();
        return false;
    }
    script.close();
    script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    const auto pid = QString::number(QCoreApplication::applicationPid());
    QString program;
    QStringList arguments;
#if defined(Q_OS_WIN)
    program = QStringLiteral("cmd.exe");
    arguments << QStringLiteral("/d") << QStringLiteral("/c") << QDir::toNativeSeparators(scriptPath) << pid << QDir::toNativeSeparators(installerPath_);
#elif defined(Q_OS_MACOS)
    program = QStringLiteral("/bin/sh");
    arguments << scriptPath << pid << installerPath_ << bundle;
#else
    program = QStringLiteral("/bin/sh");
    arguments << scriptPath << pid << installerPath_;
#endif
    if (!QProcess::startDetached(program, arguments, directory)) {
        message_ = ispentit::couldNotStartUpdateMessage();
        emit changed();
        return false;
    }
    return true;
}
