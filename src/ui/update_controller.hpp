#pragma once

#include "update_check.hpp"

#include <QObject>
#include <QString>
#include <QVariant>

class QNetworkAccessManager;
class QNetworkReply;
class QFile;

class UpdateController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool available READ available CONSTANT)
    Q_PROPERTY(bool checkEnabled READ checkEnabled WRITE setCheckEnabled NOTIFY checkEnabledChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool downloading READ downloading NOTIFY changed)
    Q_PROPERTY(qreal progress READ progress NOTIFY changed)
    Q_PROPERTY(QString remoteVersion READ remoteVersion NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(QString detail READ detail NOTIFY changed)
    Q_PROPERTY(QString resultKind READ resultKind NOTIFY changed)
public:
    explicit UpdateController(QObject* parent = nullptr);
    ~UpdateController() override;

    bool available() const;
    bool checkEnabled() const { return checkEnabled_; }
    void setCheckEnabled(bool enabled);
    bool busy() const { return busy_; }
    bool downloading() const { return downloading_; }
    qreal progress() const { return progress_; }
    QString remoteVersion() const { return remoteVersion_; }
    QString message() const { return message_; }
    QString detail() const { return detail_; }
    QString resultKind() const { return resultKind_; }

    Q_INVOKABLE void checkAutomatically();
    Q_INVOKABLE void checkNow();
    Q_INVOKABLE void skipThisVersion();
    Q_INVOKABLE void stopChecking();
    Q_INVOKABLE void install();
    Q_INVOKABLE void cancelDownload();
    Q_INVOKABLE bool handOff();

signals:
    void checkEnabledChanged();
    void changed();
    void announced();
    void installPrepared();

private:
    void beginCheck(bool interactive);
    void finishCheck(QNetworkReply* reply);
    void applyOffer(const ispentit::UpdateOfferResult& offer);
    void startDownload(const QUrl& url, const QString& fileName, qint64 maxBytes);
    void finishDownload();
    void fail(const QString& message, bool announce);
    void resetTransfer();
    bool saveChoice(const QString& key, const QVariant& value);
    bool macLocationAllowsInstall();
    QString updateDirectory() const;

    bool checkEnabled_ = true;
    bool busy_ = false;
    bool downloading_ = false;
    bool verified_ = false;
    bool interactive_ = false;
    bool smoke_ = false;
    qreal progress_ = 0;
    int generation_ = 0;
    qint64 downloadBytes_ = 0;
    qint64 downloadLimit_ = 0;
    QString remoteVersion_;
    QString message_;
    QString detail_;
    QString resultKind_;
    QString installerName_;
    QString installerUrl_;
    QString checksumUrl_;
    QString installerPath_;
    QString expectedHex_;
    QString stopReason_;
    QNetworkAccessManager* network_ = nullptr;
    QNetworkReply* reply_ = nullptr;
    QFile* downloadFile_ = nullptr;
};
