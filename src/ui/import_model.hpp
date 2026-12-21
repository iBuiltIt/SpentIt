#pragma once
#include <ispentit/document_gateway.hpp>
#include "about/about_info.hpp"
#include "update_controller.hpp"
#include <ispentit/import_view.hpp>
#include <QAbstractListModel>
#include <QStringList>
#include <QThreadPool>
#include <QVariantMap>
#include <QUrl>
#include <functional>
#include <ispentit/diagnostics.hpp>
class ImportModel final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(AboutInfo* aboutInformation READ aboutInformation CONSTANT)
    Q_PROPERTY(bool rememberWindowPosition READ rememberWindowPosition WRITE setRememberWindowPosition NOTIFY windowPreferencesChanged)
    Q_PROPERTY(QVariantMap state READ state NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool selecting READ selecting NOTIFY changed)
    Q_PROPERTY(bool openingDocument READ openingDocument NOTIFY changed)
    Q_PROPERTY(QString phase READ phase NOTIFY changed)
    Q_PROPERTY(bool canCancel READ canCancel NOTIFY changed)
    Q_PROPERTY(bool cancellationRequested READ cancellationRequested NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QStringList currencies READ currencies CONSTANT)
    Q_PROPERTY(QString suggestedPath READ suggestedPath CONSTANT)
    Q_PROPERTY(QUrl documentsFolder READ documentsFolder CONSTANT)
    Q_PROPERTY(QUrl suggestedFile READ suggestedFile CONSTANT)
    Q_PROPERTY(bool diagnosticsEnabled READ diagnosticsEnabled CONSTANT)
    Q_PROPERTY(qulonglong diagnosticGeneration READ diagnosticGeneration NOTIFY changed)
    Q_PROPERTY(bool launchHeld READ launchHeld NOTIFY launchHeldChanged)
    Q_PROPERTY(QString pendingStatement READ pendingStatement NOTIFY pendingStatementChanged)
    Q_PROPERTY(QString pendingStatementName READ pendingStatementName NOTIFY pendingStatementChanged)
    Q_PROPERTY(QString statementNotice READ statementNotice NOTIFY statementNoticeChanged)
    Q_PROPERTY(UpdateController* updates READ updates CONSTANT)
public:
    AboutInfo* aboutInformation() { return &aboutInformation_; }
    bool rememberWindowPosition() const {return rememberWindowPosition_;}
    void setRememberWindowPosition(bool);
    Q_INVOKABLE void restoreWindowPosition(QObject*);
    Q_INVOKABLE bool saveWindowPosition(QObject*);
    // Whole-number column widths remembered on this computer. Empty means the
    // ledger is still using its default ratios. Report columns are separate.
    Q_INVOKABLE QVariantList ledgerColumnWidths(bool report) const;
    Q_INVOKABLE bool saveLedgerColumnWidths(bool report, const QVariantList& widths);
    bool diagnosticsEnabled() const { return ispentit::diagnostics::Collector::instance().enabled(); }
    qulonglong diagnosticGeneration() const { return ispentit::diagnostics::Collector::instance().generation(); }
    Q_INVOKABLE void observeUi(const QVariantMap&);
    explicit ImportModel(std::unique_ptr<ispentit::app::DocumentGateway>,QObject* parent=nullptr);
    // A .ispentit file passed on the command line. A QIF, OFX, QFX, QBO, or ASO
    // file is reported by launchStatementPath and is not a document path.
    // Empty with no error means no document argument. A message means iSpentIt must not start.
    static QString launchDocumentPath(const QStringList& arguments, QString* error);
    static QString launchStatementPath(const QStringList& arguments, QString* error);
    void setLaunchDocument(const QString& path);
    // Finder can deliver the file after startup has begun. Hold the remembered-file
    // open until that delivery, or until releaseLaunchHold when no file arrived.
    enum class LaunchDelivery { ignored, open, attention };
    bool launchHeld() const { return launchHeld_; }
    void holdLaunch();
    void releaseLaunchHold();
    LaunchDelivery deliverLaunchDocument(const QString& path);
    // A statement delivered by Finder, the Dock, or the command line. The open
    // iSpentIt file stays open. The statement waits until that file is open.
    LaunchDelivery deliverLaunchStatement(const QString& path);
    Q_INVOKABLE QString launchFileKind(const QString& path) const;
    QString pendingStatement() const { return pendingStatement_; }
    QString pendingStatementName() const;
    QString statementNotice() const { return statementNotice_; }
    UpdateController* updates() { return &updates_; }
    Q_INVOKABLE void setStatementNotice(const QString& message);
    Q_INVOKABLE void refuseStatement(const QString& reason);
    Q_INVOKABLE bool holdStatement(const QString& path);
    Q_INVOKABLE void clearPendingStatement();
    Q_INVOKABLE void acceptExternalDocument(const QString& path) { deliverLaunchDocument(path); }
    ~ImportModel() override;
    QVariantMap state() const { return state_; }
    bool busy() const { return busy_; }
    bool openingDocument() const {return busy_ && (activeAction_=="open" || activeAction_=="unlock" || activeAction_=="probe");}
    bool selecting() const { return busy_ && activeAction_=="select"; }
    QString phase() const { return phase_; }
    bool canCancel() const { return busy_ && operation_ && operation_->state.load()==ispentit::app::OperationContext::available; }
    bool cancellationRequested() const { return busy_ && operation_ && operation_->state.load()==ispentit::app::OperationContext::requested; }
    Q_INVOKABLE void requestCancel();
    Q_INVOKABLE bool reorderAccounts(const QStringList& ids);
    QString error() const { return error_; }
    Q_INVOKABLE QString statusExplanation(const QString& message) const;
    QStringList currencies() const;
    QString suggestedPath() const;
    QUrl documentsFolder() const;
    QUrl suggestedFile() const;
    Q_INVOKABLE QString datasetFilename(const QString&) const;
    int rowCount(const QModelIndex& parent={}) const override;
    QVariant data(const QModelIndex&,int role) const override;
    QHash<int,QByteArray> roleNames() const override;
    Q_INVOKABLE void command(const QString& action,const QVariantMap& args={});
    Q_INVOKABLE bool passwordMatches(const QString&) const;
    Q_INVOKABLE QString suggestedDateFormat(const QString&) const;
    Q_INVOKABLE QString todayDisplay() const;
    Q_INVOKABLE QVariantMap calendarPage(const QString& display) const;
    Q_INVOKABLE QString calendarMove(const QString& iso,int days,int months=0,int years=0) const;
    Q_INVOKABLE QString dateDisplay(const QString& iso) const;
    Q_INVOKABLE QVariantMap reportPeriod(const QVariantList& periods,int index) const;
    Q_INVOKABLE QString dateFormatExample(const QString&) const;
    Q_INVOKABLE bool accountNameMatches(const QString& name,const QString& selected);
    Q_INVOKABLE bool categoryNameMatches(const QString& name,const QString& selected,bool includeChildren=false);
    Q_INVOKABLE QString newIdentity() const;
    Q_INVOKABLE QVariantMap amountValue(const QString& expression,const QString& currencyDefinition) const;
    Q_INVOKABLE QVariantMap splitAmounts(const QString& total,const QVariantList& amounts,bool automatic,const QString& currencyDefinition,int remainderIndex=0) const;
    Q_INVOKABLE int chooseSplitRemainder(const QString& total,const QVariantList& splits,const QString& currencyDefinition) const;
    Q_INVOKABLE bool pdfFileExists(const QString&) const;
    Q_INVOKABLE QUrl fileUrl(const QString&) const;
    Q_INVOKABLE QString localPath(const QUrl&) const;
    Q_INVOKABLE int selectedRowIndex() const;
    Q_INVOKABLE QVariantMap rowIdentity(int row) const;
    Q_INVOKABLE int occurrenceIndex(const QString& batch, int ordinal) const;
    Q_INVOKABLE QVariantMap rowRecord(int row) const;
signals: void windowPreferencesChanged(); void changed(); void completed(QString action,bool success); void launchHeldChanged(); void launchSettled(); void externalDocument(); void externalStatement(); void pendingStatementChanged(); void statementNoticeChanged();
private:
    AboutInfo aboutInformation_{this};
    struct Worker;
    std::shared_ptr<Worker> worker_;
    QThreadPool pool_;
    QVariantMap state_;
    std::shared_ptr<const ispentit::app::LedgerView> rows_;
    ispentit::diagnostics::Id diagnosticOperation_=0, deferredDiagnostic_=0, resumedDiagnostic_=0, diagnosticFrameRequested_=UINT64_MAX;
    bool rememberWindowPosition_=false;
    bool launchHeld_=false;
    QString pendingLaunchPath_;
    QString pendingStatement_;
    QString statementNotice_;
    bool busy_=false;
    QString error_,phase_;
    QString activeAction_;
    std::optional<QVariantMap> pendingInspection_;
    std::shared_ptr<ispentit::app::OperationContext> operation_;
    UpdateController updates_;
};
