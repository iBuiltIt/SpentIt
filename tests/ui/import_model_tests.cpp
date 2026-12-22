#include <QElapsedTimer>
#include <QThread>
#include <QScreen>
#include "import_model.hpp"
#include "store_consent.hpp"
#include <QScopeGuard>
#include <QTimer>
#include <ispentit/storage_document_gateway.hpp>
#include <QTest>
#include <QSignalSpy>
#include <QMetaProperty>
#include <QTemporaryDir>
#include <QFile>
#include <QFileInfo>
#include <QUrl>
#include <QSettings>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QQuickItem>
#include "controls_style.hpp"
#include "manual_review_preferences.h"
#include <QFont>
#include <QFontMetricsF>
#include <QRegularExpression>
#include <QAccessible>
#include <functional>
#include <QJSValue>
#include <QSet>
#include <QStyleHints>
#include <sqlite3.h>
using namespace ispentit;
// Opt-in synthetic-only tracing. Forward every event through the original
// handler/native bridge: observing notifications must not suppress the crash path.
class SplitAccessibilityTrace {
    inline static SplitAccessibilityTrace* current=nullptr;
    QAccessible::UpdateHandler previous=nullptr;
    int statusNames=0,otherNames=0,announcements=0;
    static void observe(QAccessibleEvent* event) {
        auto* self=current;
        if(event->type()==QAccessible::NameChanged) {
            if(event->object() && event->object()->objectName()=="operationPhase")++self->statusNames;
            else ++self->otherNames;
        }
        if(event->type()==QAccessible::Announcement)++self->announcements;
        QAccessible::installUpdateHandler(self->previous);
        QAccessible::updateAccessibility(event);
        QAccessible::installUpdateHandler(observe);
    }
public:
    SplitAccessibilityTrace() {
        if(qEnvironmentVariableIsSet("ISPENTIT_SPLIT_AX_TRACE")){current=this;previous=QAccessible::installUpdateHandler(observe);}
    }
    ~SplitAccessibilityTrace() {
        if(current!=this)return;
        QAccessible::installUpdateHandler(previous);current=nullptr;
        qInfo()<<"Accessibility trace: status name changes"<<statusNames<<"other name changes"<<otherNames<<"announcements"<<announcements<<"active"<<QAccessible::isActive();
    }
};
// Delegates every real storage operation; only caller acknowledgement and
// outcome-query failures are injected. These tests never replace durability.
class OutcomeGateway final : public app::DocumentGateway, public app::ImportRepository {
public:
    std::unique_ptr<app::DocumentGateway> inner=storage::document_gateway();
    enum Fault { none, before, after, unknown } fault=none;
    bool attempted=false,cancelAfterOpen=false,failAccountRefresh=false,failAccountSelection=false;
    QString groupFaultAction;bool groupInjected=false,cancelGroupResume=false;
    app::ImportRepository& repo() const { return inner->repository(); }
    mutable int unmergePreviews=0,legacyUnmergeQueries=0;
    app::UnmergePreview preview_unmerge(const std::vector<imports::Occurrence>& selected) const override {++unmergePreviews;return repo().preview_unmerge(selected);}
    bool can_unmerge(const std::vector<imports::Occurrence>& selected) const override {++legacyUnmergeQueries;return repo().can_unmerge(selected);}
    std::string unmerge_notice(const std::vector<imports::Occurrence>& selected) const override {++legacyUnmergeQueries;return repo().unmerge_notice(selected);}
    bool failReviewRefresh=false;
    bool delayClose=false,failClose=false;
    void check_file(const app::OperationContext& context) override {inner->check_file(context);}
    void close_verified(const app::OperationContext& context) override {
        if(failClose)throw std::runtime_error("Injected close failure");
        if(delayClose){context.checkpoint("Checking file");QThread::msleep(1000);}
        inner->close_verified(context);
    }
    app::ReviewSheet review_sheet() const override {if(failReviewRefresh && attempted)throw std::runtime_error("Injected Review refresh failure");return repo().review_sheet();}
    app::ReviewReceipt merge_review_batch(std::string_view id,const std::vector<app::ReviewAnswer>& answers,const app::OperationContext& context) override {const bool lose=groupBefore("review_batch");auto result=repo().merge_review_batch(id,answers,context);if(lose)throw std::runtime_error("Injected lost batch acknowledgement");return result;}
    std::optional<app::ReviewReceipt> review_outcome(std::string_view id) const override {if(attempted && fault==unknown && groupFaultAction=="review_batch")throw app::OperationOutcomeUnknown();return repo().review_outcome(id);}

    void create(const std::filesystem::path& p,bool mode,std::string_view pw,std::string_view name,const Currency& c,std::string_view day) override {inner->create(p,mode,pw,name,c,day);}
    void open(const std::filesystem::path& p,std::optional<std::string> pw) override {inner->open(p,std::move(pw));}
    void open_controlled(const std::filesystem::path& p,std::optional<std::string> pw,const app::OperationContext& c) override {inner->open_controlled(p,std::move(pw),c);if(cancelAfterOpen)c.request();}
    void close() override {inner->close();}
    void backup(const std::filesystem::path& p) override {inner->backup(p);}
    void backup_controlled(const std::filesystem::path& p,const app::OperationContext& context) override {inner->backup_controlled(p,context);}
    app::ImportRepository& repository() override {return *this;}
    bool action_preparing() const override{return repo().action_preparing();}
    app::ActionToken action_token() const override{return repo().action_token();}
    std::optional<app::ActionSummary> action_head() const override{return repo().action_head();}
    app::UndoPreview preview_undo(std::string_view id,const app::ActionToken& token) const override{return repo().preview_undo(id,token);}
    app::ActionReceipt undo_action(std::string_view id,const app::UndoPreview& preview) override{
        const bool lose=groupBefore("undo_action");auto result=repo().undo_action(id,preview);
        if(lose)throw std::runtime_error("Injected lost Undo acknowledgement");return result;
    }
    std::optional<app::ActionReceipt> undo_action_outcome(std::string_view id,const app::UndoPreview& preview) const override{
        if(attempted && fault==unknown && groupFaultAction=="undo_action")throw app::OperationOutcomeUnknown();
        return repo().undo_action_outcome(id,preview);
    }
    app::AccountHistoryPage account_change_history(std::int64_t account,std::int64_t before,std::size_t limit,const std::optional<imports::Occurrence>& focus) const override {return repo().account_change_history(account,before,limit,focus);}
    std::string action_display_label(const app::ActionSummary& action) const override {return repo().action_display_label(action);}
    std::vector<app::HistoryFieldChange> action_field_changes(const app::ActionSummary& action) const override {return repo().action_field_changes(action);}
    app::ConnectedUndoPreview preview_connected_undo(std::string_view id,const app::ActionToken& token) const override {return repo().preview_connected_undo(id,token);}
    app::ActionReceipt undo_connected(std::string_view operation,const app::ConnectedUndoPreview& preview) override {return repo().undo_connected(operation,preview);}
    std::optional<app::ActionReceipt> undo_connected_outcome(std::string_view operation,const app::ConnectedUndoPreview& preview) const override {return repo().undo_connected_outcome(operation,preview);}

    std::int64_t next_account_identity() const override{return repo().next_account_identity();}
    qif::Result parsed_source(std::string_view id,const std::function<void()>& checkpoint={}) const override{return repo().parsed_source(id,checkpoint);}
    app::ImportRepairProgress repair_progress(std::string_view id) const override{return repo().repair_progress(id);}
    std::vector<app::MissingImportCategories> missing_import_categories() const override {return repo().missing_import_categories();}
    void resolve_import_categories(std::string_view source,const std::vector<std::string>& names,app::OperationContext& c) override {repo().resolve_import_categories(source,names,c);}
    std::vector<app::ImportGroup> import_groups() const override{return repo().import_groups();}
    std::optional<app::ImportGroup> import_group_outcome(std::string_view id) const override {if(attempted && fault==unknown && !groupFaultAction.isEmpty())throw std::runtime_error("Injected unknown import outcome");return repo().import_group_outcome(id);}
    bool groupBefore(const QString& action){if(groupFaultAction!=action || groupInjected)return false;attempted=true;groupInjected=true;if(fault==before)throw std::runtime_error("Injected before import operation");return fault==after || fault==unknown;}
    app::ImportGroup prepare_import_group(std::string_view id,std::string_view bytes,qif::DateOrder profile,const std::vector<app::ImportAccountMapping>& mappings,app::OperationContext& context,std::string_view label="qif") override {const bool lose=groupBefore("capture");auto result=repo().prepare_import_group(id,bytes,profile,mappings,context,label);if(lose)throw std::runtime_error("Injected lost capture acknowledgement");return result;}
    app::ImportGroup resume_import_group(std::string_view id,app::OperationContext& context) override {if(cancelGroupResume)context.request();const bool lose=groupBefore("resume");auto result=repo().resume_import_group(id,context);if(lose)throw std::runtime_error("Injected lost resume acknowledgement");return result;}
    void review_import_balance(std::string_view id,std::size_t source,std::int64_t revision,app::ReportedBalanceChoice choice,std::string_view date) override {const bool lose=groupBefore("balance");repo().review_import_balance(id,source,revision,choice,date);if(lose)throw std::runtime_error("Injected lost balance acknowledgement");}
    bool retainInterruptedImportForReview=false;
    bool cleanup_incomplete_imports(std::string_view id={}) override {return !retainInterruptedImportForReview && repo().cleanup_incomplete_imports(id);}
    bool startup_import_cleanup() const override {return repo().startup_import_cleanup();}
    void abort_import_group(std::string_view id) override {const bool lose=groupBefore("abort");repo().abort_import_group(id);if(lose)throw std::runtime_error("Injected lost Abort acknowledgement");}
    app::Account account() const override {return repo().account();}
    std::vector<app::AccountAlias> account_aliases() const override {return repo().account_aliases();}
    std::optional<std::int64_t> resolve_account_name(std::string_view name) const override {return repo().resolve_account_name(name);}
    std::vector<app::Account> accounts() const override {if(attempted && failAccountRefresh)throw std::runtime_error("Injected account refresh failure");return repo().accounts();}
    void select_account(std::int64_t id) override {if(attempted && failAccountSelection)throw std::runtime_error("Injected selection failure");repo().select_account(id);}
    app::Account create_account(std::int64_t id,std::string_view name,const Currency& c,std::string_view date) override {
        attempted=true;if(fault==before)throw std::runtime_error("Injected failure before account creation");
        auto result=repo().create_account(id,name,c,date);
        if(fault==after || fault==unknown)throw std::runtime_error("Injected lost account acknowledgement");return result;
    }
    std::optional<app::AccountCreation> account_creation_outcome(std::int64_t id) const override {
        if(attempted && fault==unknown)throw std::runtime_error("Injected account outcome failure");return repo().account_creation_outcome(id);
    }
    bool transfers_supported() const override {return true;}
    std::int64_t transfer_sequence() const override {return repo().transfer_sequence();}
    std::vector<app::TransferView> transfers() const override {return repo().transfers();}
    app::TransferPreview preview_transfer(const app::TransferRequest& request) const override {return repo().preview_transfer(request);}
    app::TransferReceipt apply_transfer(std::string_view operation,const app::TransferRequest& request) override {
        attempted=true;if(fault==before)throw std::runtime_error("Injected failure before transfer");
        const bool already=repo().transfer_outcome(operation).has_value();auto result=repo().apply_transfer(operation,request);if(!already && (fault==after || fault==unknown))throw std::runtime_error("Injected lost transfer acknowledgement");return result;
    }
    std::optional<app::TransferReceipt> transfer_outcome(std::string_view operation) const override {
        if(attempted && fault==unknown)throw std::runtime_error("Injected transfer outcome failure");return repo().transfer_outcome(operation);
    }
    std::vector<app::TransferJournalEntry> transfer_journal() const override {return repo().transfer_journal();}
    void opening(std::int64_t r,std::string_view d,const Money& m) override {repo().opening(r,d,m);}
    std::vector<app::BatchInfo> batches() const override {return repo().batches();}
    app::BatchInfo ingest(std::string_view id,std::string_view b,qif::DateOrder p) override {return repo().ingest(id,b,p);}
    std::string evidence(std::string_view b) const override {return repo().evidence(b);}
    app::RowView row(const imports::Occurrence& o) const override {return repo().row(o);}
    app::ReviewReceipt edit_transaction(std::string_view op,const imports::Occurrence& id,std::int64_t revision,const std::optional<app::EntryToken>& token,const imports::DraftRow& draft) override {return repo().edit_transaction(op,id,revision,token,draft);}
    bool can_undo_transaction_edit(std::string_view op) const override {return repo().can_undo_transaction_edit(op);}
    app::ReviewReceipt undo_transaction_edit(std::string_view op,std::string_view edit) override {return repo().undo_transaction_edit(op,edit);}
    void save(const imports::Occurrence& o,std::int64_t r,const imports::DraftRow& d) override {repo().save(o,r,d);}
    void decide(const imports::Occurrence& o,std::int64_t r,const imports::Decision& d) override {repo().decide(o,r,d);}
    void discard(std::string_view b,std::int64_t r) override {repo().discard(b,r);}
    bool transaction_accepted(const imports::Occurrence& id) const override{return repo().transaction_accepted(id);}
    app::CommittedEntry committed_entry(const imports::Occurrence& id) const override{return repo().committed_entry(id);}
    app::ReviewReceipt answer_review(std::string_view op,const app::ReviewAnswer& a) override{return repo().answer_review(op,a);}
    app::ReviewReceipt undo_review(std::string_view op) override{return repo().undo_review(op);}
    std::string local_preferences_identity() const override{return repo().local_preferences_identity();}
    app::AcceptanceReview acceptance_review(const std::set<std::int64_t>& accounts={}) const override{return repo().acceptance_review(accounts);}
    app::AcceptanceReceipt accept_all(std::string_view op,bool ignore=false,const std::set<std::int64_t>& accounts={}) override {
        attempted=true;if(fault==before)throw std::runtime_error("Injected failure before commit");
        auto receipt=repo().accept_all(op,ignore,accounts);if(fault==after || fault==unknown)throw std::runtime_error("Injected lost commit acknowledgement");return receipt;
    }
    std::optional<app::AcceptanceReceipt> acceptance_outcome(std::string_view op) const override {if(attempted && fault==unknown)throw std::runtime_error("Injected outcome lookup failure");return repo().acceptance_outcome(op);}
    app::ImportResult import_result(std::string_view id) const override{return repo().import_result(id);}
    std::vector<app::UndoableImport> undoable_imports() const override{return repo().undoable_imports();}
    app::RollbackReview review_import_undo(std::string_view source) const override{return repo().review_import_undo(source);}
    app::RollbackReceipt undo_import(std::string_view op,std::string_view source,std::int64_t token) override{const bool lose=groupBefore("undo_import");auto result=repo().undo_import(op,source,token);if(lose)throw std::runtime_error("Injected lost import undo acknowledgement");return result;}
    std::optional<app::RollbackReceipt> import_undo_outcome(std::string_view op,std::string_view source) const override{if(attempted && fault==unknown && groupFaultAction=="undo_import")throw app::OperationOutcomeUnknown();return repo().import_undo_outcome(op,source);}
    app::RollbackReview rollback_review() const override{return repo().rollback_review();}
    app::RollbackReceipt rollback_account(std::string_view op,std::int64_t token) override{return repo().rollback_account(op,token);}
    std::optional<app::RollbackReceipt> rollback_outcome(std::string_view op) const override{return repo().rollback_outcome(op);}
    app::Receipt commit(std::string_view b,std::int64_t r,std::string_view op) override {
        attempted=true;
        if(fault==before) throw std::runtime_error("Injected failure before commit");
        auto receipt=repo().commit(b,r,op);
        if(fault==after || fault==unknown) throw std::runtime_error("Injected lost commit acknowledgement");
        return receipt;
    }
    std::optional<app::Receipt> outcome(std::string_view op) const override {
        if(attempted && fault==unknown) throw std::runtime_error("Injected outcome lookup failure");
        return repo().outcome(op);
    }
    std::vector<app::LedgerRow> ledger(bool p) const override {return repo().ledger(p);}
    std::vector<app::LedgerRow> current_ledger() const override {return repo().current_ledger();}
    Money balance() const override {return repo().balance();}
    std::vector<std::pair<std::int64_t,Money>> balances() const override {return repo().balances();}
    Money committed_balance() const override {return repo().committed_balance();}
    std::optional<Money> projected_balance() const override {return repo().projected_balance();}
    std::vector<app::AccountBalance> account_balances() const override {return repo().account_balances();}
};
class ImportUiTests : public QObject {
    Q_OBJECT
    QTemporaryDir settings;
    static QQuickItem* visualItem(QQuickItem* parent,const QString& name) {
        if(parent->objectName()==name) return parent;
        for(auto* child:parent->childItems()) if(auto* found=visualItem(child,name)) return found;
        return nullptr;
    }
    static void checkDialogButtons(QObject* dialog,const QStringList& names) {
        // Exercise a larger UI font even on hosts where equal-width buttons fit.
        auto font=dialog->property("font").value<QFont>();
        font.setPixelSize(18);
        QVERIFY(dialog->setProperty("font",font));
        auto* footer=dialog->property("footer").value<QQuickItem*>();
        QVERIFY(footer);
        for(const auto& name:names) {
            auto* button=visualItem(footer,name);
            QVERIFY2(button,qPrintable(name));
            QTRY_VERIFY2(button->width()>=button->implicitWidth(),qPrintable(name));
        }
        QTRY_VERIFY(footer->property("contentWidth").toReal()<=footer->property("availableWidth").toReal());
    }
    static QVariantMap selected(const ImportModel& m) { return m.state().value("selected").toMap(); }
    static QString fixture(const QString& dir,const QByteArray& bytes) {
        const auto path=dir+"/synthetic.qif";QFile file(path);if(!file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size())qFatal("Fixture failed");return path;
    }
    void run(ImportModel& model,const QString& action,const QVariantMap& args={},bool success=true) {
        auto request=args;if(action=="import" && !request.contains("account"))request["account"]=model.state().value("accountId");model.command(action,request);QTRY_VERIFY_WITH_TIMEOUT(!model.busy(),30000);
        QVERIFY2(model.error().isEmpty()==success,qPrintable(action+": "+model.error()));
        if(success && action=="resolve_import_categories" && model.diagnosticsEnabled()) {
            const auto observed=diagnostics::Collector::instance().snapshot();
            QCOMPARE(observed.latest.action,diagnostics::Action::resolve_import_categories);
            QCOMPARE(observed.latest.result,diagnostics::Result::succeeded);
            QCOMPARE(observed.latest.persistence,diagnostics::Persistence::confirmed_saved);
            QVERIFY(observed.latest.delivered!=0);
            QVERIFY(observed.metrics[static_cast<unsigned>(diagnostics::Code::import_category_resolution)].calls>0);
        }
        if(success && (action=="import" || action=="map_import"))for(const auto& item:model.state().value("importCategoryDecisions").toList()){const auto d=item.toMap();run(model,"resolve_import_categories",{{"source",d.value("source")},{"selected",d.value("names")}});}
        if(success && (action=="create" || action=="open" || action=="unlock")) {const auto pinned=pinUnsavedAutomaticReviewOff(model);QVERIFY2(pinned.isEmpty(),qPrintable(pinned));}
    }
    void endUndoSession(ImportModel& m) {
        const auto path=m.state().value("path"),account=m.state().value("accountId");
        run(m,"close");run(m,"open",{{"path",path}});run(m,"select_account",{{"id",account}});
    }
    void create(ImportModel& m,const QString& path) {
        run(m,"create",{{"path",path},{"protected",false},{"name","Synthetic test"},{"currency","CAD"}});
    }
private slots:
    void unmergeSelectionUsesOnePreview() {
        QTemporaryDir dir;auto gateway=std::make_unique<OutcomeGateway>();auto* seam=gateway.get();ImportModel m(std::move(gateway));
        create(m,dir.path()+"/doc");
        run(m,"import",{{"path",fixture(dir.path(),"D1/1/2026\nT-1\nPFirst\n^\nD2/1/2026\nT-2\nPSecond\n^\n")},{"profile","DMY"}});
        const auto batch=selected(m).value("batch").toString();
        const auto before=seam->unmergePreviews;
        run(m,"inspect",{{"batch",batch},{"ordinal",1}});
        QCOMPARE(seam->unmergePreviews,before+1);
        QCOMPARE(seam->legacyUnmergeQueries,0);
        QVERIFY(!m.state().value("canUnmerge").toBool());
        QVERIFY(m.state().value("unmergeNotice").toString().isEmpty());
    }
    void unmergeRestoresNewPostingAfterAcceptance() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);
        engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());
        create(m,dir.path()+"/doc");
        run(m,"import",{{"path",fixture(dir.path(),"D3/1/2026\nT-4\nPRed\n^\nD3/1/2026\nT-4\nPBlue\n^\n")},{"profile","DMY"}});
        const auto batch=selected(m).value("batch").toString();
        const QVariantMap kept{{"batch",batch},{"ordinal",0}},hidden{{"batch",batch},{"ordinal",1}};
        run(m,"review_answer",{{"question","selected"},{"generation",m.state().value("reviewGeneration")},
            {"answer","merge"},{"selected",QVariantList{kept,hidden}},{"survivor",kept}});
        run(m,"commit");
        run(m,"inspect",kept);
        const auto undo=m.state().value("actionUndo");
        auto* menu=engine.rootObjects().front()->findChild<QObject*>("unmergeSelection");
        QVERIFY(menu && menu->property("enabled").toBool());
        QVERIFY(QMetaObject::invokeMethod(menu,"triggered"));
        QTRY_VERIFY(!m.busy());
        const bool rules=m.state().value("rulesSupported").toBool();
        if(rules) {
            QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
            QVERIFY(m.state().value("actionUndo")!=undo);
            QCOMPARE(m.state().value("balance").toString(),QString("-8.00"));
            QVERIFY(m.occurrenceIndex(batch,1)>=0);
        } else {
            QVERIFY(m.error().contains("Undo Accept transactions in Change history"));
            QCOMPARE(m.state().value("actionUndo"),undo);
            QCOMPARE(m.state().value("balance").toString(),QString("-4.00"));
            QVERIFY(m.occurrenceIndex(batch,1)<0);
        }
        if(qEnvironmentVariableIsSet("ISPENTIT_TEST_DIAGNOSTICS")){
            const auto observed=diagnostics::Collector::instance().snapshot().latest;
            QCOMPARE(observed.action,diagnostics::Action::unmerge);
            QCOMPARE(observed.persistence,rules?diagnostics::Persistence::confirmed_saved:diagnostics::Persistence::confirmed_unchanged);
        }
        if(rules) {
            run(m,"inspect",hidden);
            QVERIFY(selected(m).value("editable").toBool());
            QVERIFY(selected(m).value("hasImportedOriginal").toBool());
            QCOMPARE(selected(m).value("draft").toMap().value("payee").toString(),QString("Blue"));
        }
    }
    void commonUndoDirtyTargetAndTextUndo() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());
        auto* root=engine.rootObjects().front();auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        create(m,dir.path()+"/doc");run(m,"import",{{"path",fixture(dir.path(),"D1/1/2026\nT-10\nPOriginal\n^\n")},{"profile","DMY"}});
        auto* payee=root->findChild<QQuickItem*>("durablePayee");QVERIFY(payee);
        const auto save=[&](const QString& name){payee->setProperty("text",name);QVERIFY(QMetaObject::invokeMethod(payee,"textEdited"));QVERIFY(QMetaObject::invokeMethod(root,"saveEditor"));QTRY_VERIFY(!m.busy());QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));};
        save("A");const auto first=m.state().value("actionUndo").toMap();
        payee->setProperty("text","B");QVERIFY(QMetaObject::invokeMethod(payee,"textEdited"));QVERIFY(QMetaObject::invokeMethod(root,"undoEdit"));
        QVERIFY(root->findChild<QObject*>("unsavedDialog")->property("visible").toBool());QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("guardSave"),"clicked"));
        QTRY_VERIFY(!m.busy());QTRY_COMPARE(selected(m).value("draft").toMap().value("payee").toString(),QString("B"));
        QVERIFY(!root->findChild<QObject*>("actionUndoConfirm")->property("visible").toBool());QVERIFY(m.state().value("actionUndo").toMap().value("id")!=first.value("id"));
        run(m,"undo_action",first,false);QCOMPARE(selected(m).value("draft").toMap().value("payee").toString(),QString("B"));
        QVERIFY(QMetaObject::invokeMethod(root,"undoEdit"));QVERIFY(!root->findChild<QObject*>("actionUndoConfirm")->property("visible").toBool());
        QCOMPARE(root->property("pendingUndo").toMap().value("count").toInt(),1);QVERIFY(!root->property("pendingUndo").toMap().value("accounts").toString().isEmpty());
        QTRY_VERIFY(!m.busy());QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QTRY_COMPARE(selected(m).value("draft").toMap().value("payee").toString(),QString("A"));
        const auto token=m.state().value("actionUndo");payee->forceActiveFocus();payee->setProperty("cursorPosition",1);QTest::keyClick(window,Qt::Key_X);QTest::keySequence(window,QKeySequence::Undo);
        QTRY_COMPARE(payee->property("text").toString(),QString("A"));QCOMPARE(m.state().value("actionUndo"),token);QVERIFY(!root->findChild<QObject*>("actionUndoConfirm")->property("visible").toBool());
    }
    void statementHeaderRefusalBeforeMapping() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); ImportModel m(storage::document_gateway());
        create(m,dir.path()+"/doc");
        const auto source=QFileInfo(QString::fromUtf8(ISPENTIT_REVIEW_FIXTURE)).absoluteDir().filePath("../statements/bank-sgml.ofx");
        QFile original(source); QVERIFY(original.open(QIODevice::ReadOnly)); const auto bytes=original.readAll();
        const auto accounts=m.state().value("accounts").toList();
        for(bool conflict : {false,true}) {
            auto malformed=bytes;
            malformed.replace("<BALAMT>10.00",conflict?"<BALAMT>10.00\n<BALAMT>20.00":"<BALAMT>1.001");
            const auto path=dir.path()+"/malformed.ofx";
            QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write(malformed),malformed.size()); file.close();
            run(m,"import",{{"path",path}},false);
            QVERIFY(m.error().contains(conflict?"conflicting fields":"balance could not be read"));
            QVERIFY(m.state().value("importPlan").toList().isEmpty());
            QVERIFY(!m.state().value("importDestination").toBool());
            QCOMPARE(m.state().value("accounts").toList(),accounts);
        }
        run(m,"import",{{"path",source}});
        QCOMPARE(m.state().value("importPlan").toList().size(),1);
        run(m,"cancel_import_mapping"); run(m,"close");
    }
    void qifImportNeedsAnActiveAccount() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); ImportModel m(storage::document_gateway());
        create(m,dir.path()+"/doc");
        run(m,"archive_account",{{"operation",m.newIdentity()}});
        QCOMPARE(m.state().value("accounts").toList().size(),0);
        const QByteArray named="!Account\nNSynthetic test\nTBank\n^\n!Type:Bank\nD2026-02-01\nT-4\nPArchived import\n^\n";
        const auto namedPath=fixture(dir.path(),named);
        const auto refused=QString("There is no active account. This statement file does not name a currency, so iSpentIt uses an active account's currency. Reactivate an account, then import the file again. Nothing was imported.");
        run(m,"import",{{"path",namedPath},{"account",""}},false);
        QCOMPARE(m.error(),refused);
        QVERIFY(m.state().value("importPlan").toList().isEmpty());
        QVERIFY(!m.state().value("importDestination").toBool());
        QCOMPARE(m.state().value("accounts").toList().size(),0);
        const auto plain=dir.path()+"/plain.qif";
        QFile plainFile(plain); QVERIFY(plainFile.open(QIODevice::WriteOnly));
        const QByteArray plainBytes="!Type:Bank\nD2026-02-02\nT-1\nPNo account section\n^\n";
        QCOMPARE(plainFile.write(plainBytes),plainBytes.size()); plainFile.close();
        run(m,"import",{{"path",plain},{"account",""}},false);
        QCOMPARE(m.error(),refused);
        QVERIFY(!m.state().value("importDestination").toBool());
        run(m,"select_account",{{"id","1"}});
        run(m,"reactivate_account",{{"operation",m.newIdentity()}});
        QCOMPARE(m.state().value("accounts").toList().size(),1);
        run(m,"import",{{"path",fixture(dir.path(),named)},{"account",""}});
        QCOMPARE(m.state().value("accountId").toString(),"1");
        QVERIFY(m.error().isEmpty());
    }
    void importRoutingAndLedgerCleanup() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());create(m,dir.path()+"/document");
        run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"create_account",{{"id","2"},{"name","Other"},{"currency","CAD"},{"date","2026-01-01"}});
        const auto unnamed=fixture(dir.path(),"!Type:Bank\nD2026-02-01\nT-1\nPAnonymous\n^\n");
        run(m,"import",{{"path",unnamed},{"account",""}});QVERIFY(m.state().value("importDestination").toBool());QCOMPARE(m.rowCount(),1);
        run(m,"confirm_import_destination",{{"account","1"}});QCOMPARE(m.state().value("accountId").toString(),"1");QCOMPARE(m.state().value("balance").toString(),"-1.00");
        auto named=fixture(dir.path(),"!Account\nNOther\nTBank\n^\n!Type:Bank\nD2026-02-02\nT-2\nPNamed\n^\n");
        run(m,"import",{{"path",named},{"account","1"}});QCOMPARE(m.state().value("importPlan").toList().size(),1);run(m,"cancel_import_mapping");
        run(m,"import",{{"path",named},{"account",""}});QVERIFY(m.state().value("importPlan").toList().isEmpty());QCOMPARE(m.state().value("accountId").toString(),"2");QCOMPARE(m.state().value("balance").toString(),"-2.00");
        named=fixture(dir.path(),"!Account\nNUnknown\nTBank\n^\n!Type:Bank\nD2026-02-03\nT-3\nPUnknown\n^\n");run(m,"import",{{"path",named},{"account",""}});QCOMPARE(m.state().value("importPlan").toList().size(),1);run(m,"cancel_import_mapping");
        const auto ofx=QFileInfo(QString::fromUtf8(ISPENTIT_REVIEW_FIXTURE)).absoluteDir().filePath("../statements/bank-sgml.ofx");
        run(m,"import",{{"path",ofx},{"account",""}});QCOMPARE(m.state().value("importPlan").toList().size(),1);
        run(m,"map_import",{{"mappings",QVariantList{QVariantMap{{"source",0},{"account","1"},{"create",false}}}}});
        run(m,"import",{{"path",ofx},{"account",""}});QVERIFY(m.state().value("importPlan").toList().isEmpty());QCOMPARE(m.state().value("accountId").toString(),"1");QVERIFY(m.state().value("importFeedback").toString().contains("already present"));
        run(m,"import",{{"path",ofx},{"account","2"}});QCOMPARE(m.state().value("importPlan").toList().size(),1);run(m,"cancel_import_mapping");
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        QCOMPARE(window->title(),"iSpentIt — "+m.state().value("displayPath").toString());
        QVERIFY(!window->findChild<QObject*>("resumeImport"));QVERIFY(!window->findChild<QObject*>("viewSourceFile"));QVERIFY(!window->findChild<QObject*>("reviewRecord"));QVERIFY(!window->findChild<QObject*>("bulkRemove"));
        QVERIFY(window->findChild<QObject*>("importStatement"));QVERIFY(window->findChild<QObject*>("commitImport"));QVERIFY(window->findChild<QObject*>("discardImport"));QVERIFY(!window->findChild<QObject*>("settingsCheckFile"));
        run(m,"close");run(m,"probe",{{"path",QDir::homePath()+"/ispentit-missing-title-fixture.ispentit"}},false);QCOMPARE(m.state().value("displayPath").toString(),"~/ispentit-missing-title-fixture.ispentit");
    }
    void ledgerDuplicateReview() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        create(m,dir.path()+"/doc");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT-10\nPOlder A\n^\nD2026-02-01\nT-10\nPOlder B\n^\nD2026-02-01\nT-2\nPNeighbour\n^\n")}});
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT-10\nPNew download\n^\n")}});
        const auto questions=m.state().value("reviewQuestions").toList();QCOMPARE(questions.size(),1);
        QVariantMap fresh,old,other;for(const auto& v:questions[0].toMap().value("rows").toList()){const auto r=v.toMap();if(r.value("payee")=="New download")fresh=r;else if(r.value("payee")=="Older A")old=r;else if(r.value("payee")=="Older B")other=r;}
        QVERIFY(!fresh.isEmpty());QCOMPARE(fresh.value("duplicateCandidates").toList().size(),2);
        run(m,"select",{{"row",m.occurrenceIndex(fresh.value("batch").toString(),fresh.value("ordinal").toInt())}});
        QTRY_COMPARE(window->property("duplicateOriginKey").toString(),fresh.value("key").toString());
        auto* selectedCount=visualItem(window->contentItem(),"ledgerSelectionCount");QVERIFY(selectedCount);QCOMPARE(selectedCount->property("text").toString(),"Selected: 1");
        run(m,"select",{{"mode","all"}});QCOMPARE(selectedCount->property("text").toString(),"Selected: 4");
        run(m,"select",{{"mode","none"}});QCOMPARE(selectedCount->property("text").toString(),"Selected: 0");
        run(m,"select",{{"row",m.occurrenceIndex(fresh.value("batch").toString(),fresh.value("ordinal").toInt())}});
        auto click=[&](const char* name){auto* item=visualItem(window->contentItem(),QString::fromUtf8(name));if(!item)return false;return QMetaObject::invokeMethod(item,"clicked");};
        QTRY_VERIFY(visualItem(window->contentItem(),"ledgerDuplicateMerge"));QVERIFY(!visualItem(window->contentItem(),"ledgerDuplicateMerge")->isEnabled());
        const auto indexOf=[&](const QVariantMap& row){return m.occurrenceIndex(row.value("batch").toString(),row.value("ordinal").toInt());};
        const auto rowItem=[&](const QVariantMap& row){return visualItem(window->contentItem(),QString("ledgerRow_%1").arg(indexOf(row)));};
        const auto role=[&](const QVariantMap& row){const auto item=rowItem(row);return item?item->property("duplicateRole").toString():QString();};
        QTRY_VERIFY(rowItem(fresh) && rowItem(old) && rowItem(other));
        QVERIFY(role(fresh).isEmpty() && role(old).isEmpty() && role(other).isEmpty());
        QVERIFY(rowItem(other)->property("possibleDuplicate").toBool());
        auto* picker=visualItem(window->contentItem(),"ledgerDuplicateCandidates");QVERIFY(picker);
        const auto pickerModel=picker->property("model");
        const auto options=pickerModel.metaType()==QMetaType::fromType<QJSValue>()
            ?pickerModel.value<QJSValue>().toVariant().toList():pickerModel.toList();
        QCOMPARE(options.size(),2);
        int otherOption=-1;
        for(int i=0;i<2;++i){
            const auto option=options[i].toMap();
            const bool isOther=option.value("key")==other.value("key");
            const auto& posting=isOther?other:old;
            const auto balance=m.rowRecord(indexOf(posting)).value("balance").toString();
            QCOMPARE(option.value("key"),posting.value("key"));
            QCOMPARE(m.state().value("duplicateBalances").toMap().value(posting.value("key").toString()).toString(),balance);
            const auto label=option.value("label").toString();
            QVERIFY2(label.contains("Balance "+balance),qPrintable(label));
            if(isOther)otherOption=i;
        }
        QVERIFY(otherOption>=0);
        QVERIFY(QMetaObject::invokeMethod(picker,"activated",Q_ARG(int,otherOption)));
        QTRY_COMPARE(role(fresh),"Selected");QTRY_COMPARE(role(other),"Match");QVERIFY(role(old).isEmpty());
        run(m,"select",{{"row",m.occurrenceIndex(old.value("batch").toString(),old.value("ordinal").toInt())}});
        QTRY_COMPARE(window->property("duplicateCandidateKey").toString(),old.value("key").toString());
        QTRY_COMPARE(role(old),"Match");QVERIFY(role(other).isEmpty());
        auto* survivor=visualItem(window->contentItem(),"ledgerDuplicateSurvivor");QVERIFY(survivor);
        QCOMPARE(survivor->property("text").toString(),"Keeps the Match row.");
        const auto oldBalance=m.rowRecord(indexOf(old)).value("balance").toString();
        if(!qEnvironmentVariableIsEmpty("ISPENTIT_LEDGER_PREVIEW")){QTest::qWait(100);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_LEDGER_PREVIEW")));}
        // Revealing a filtered-out candidate is explicit and clears that filter.
        run(m,"query",{{"filter","payee:New"}});
        QCOMPARE(indexOf(old),-1);
        QCOMPARE(m.state().value("duplicateBalances").toMap().value(old.value("key").toString()).toString(),oldBalance);
        QVERIFY(click("ledgerDuplicateShow"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY(m.state().value("filter").toString().isEmpty());
        QVERIFY(m.occurrenceIndex(old.value("batch").toString(),old.value("ordinal").toInt())>=0);
        QVERIFY(click("ledgerDuplicateSeparate"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("reviewQuestions").toList()[0].toMap().value("rows").toList().size(),2);QCOMPARE(m.rowCount(),5);QCOMPARE(m.state().value("balance").toString(),"-32.00");
        auto undoShortcut=[&]{auto* ledger=visualItem(window->contentItem(),"durableLedger");if(!ledger)return false;ledger->forceActiveFocus();QTest::keySequence(window,QKeySequence::Undo);return true;};
        QVERIFY(undoShortcut());QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QCOMPARE(m.state().value("reviewQuestions").toList()[0].toMap().value("rows").toList().size(),3);
        // Reset the origin explicitly, choose a pair, and merge without a survivor dialog.
        QVERIFY(QMetaObject::invokeMethod(window,"showDuplicateInLedger",Q_ARG(QVariant,fresh),Q_ARG(QVariant,fresh)));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
        run(m,"select",{{"row",m.occurrenceIndex(old.value("batch").toString(),old.value("ordinal").toInt())}});
        QVERIFY(click("ledgerDuplicateMerge"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QVERIFY(!window->findChild<QObject*>("reviewSurvivor")->property("visible").toBool());QCOMPARE(m.rowCount(),4);QCOMPARE(m.state().value("balance").toString(),"-22.00");QVERIFY(m.occurrenceIndex(old.value("batch").toString(),old.value("ordinal").toInt())>=0);QCOMPARE(m.occurrenceIndex(fresh.value("batch").toString(),fresh.value("ordinal").toInt()),-1);
        QVERIFY(m.state().value("mergedRows").toMap().contains(old.value("key").toString()));
        QVERIFY(indexOf(other)>=0);
        QVERIFY(undoShortcut());QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QCOMPARE(m.rowCount(),5);
        QVERIFY(!m.state().value("mergedRows").toMap().contains(old.value("key").toString()));
        QVERIFY(QMetaObject::invokeMethod(window,"showDuplicateInLedger",Q_ARG(QVariant,fresh),Q_ARG(QVariant,fresh)));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
        QVERIFY(click("ledgerDuplicateNone"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));QCOMPARE(m.state().value("reviewCount").toInt(),0);QCOMPARE(m.rowCount(),5);
    }
    void ledgerManualMergeMarksAcceptedSurvivor() {
        QTemporaryDir dir;
        ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("workflow",&m);
        engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
        QVERIFY(window);
        window->show();
        create(m,dir.path()+"/doc");
        QVERIFY(!m.state().value("autoMerge").toBool());
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT-10\nPOlder\n^\n")}});
        run(m,"commit");
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT-10\nPNew download\n^\n")}});
        const auto questions=m.state().value("reviewQuestions").toList();
        QCOMPARE(questions.size(),1);
        QVariantMap fresh,kept;
        for(const auto& value:questions.front().toMap().value("rows").toList()){
            const auto row=value.toMap();
            if(row.value("committed").toBool())kept=row;
            else fresh=row;
        }
        QVERIFY(!kept.isEmpty() && !fresh.isEmpty());
        window->setProperty("currentPage","ledger");
        window->setProperty("editorClosed",true);
        const auto freshIndex=m.occurrenceIndex(fresh.value("batch").toString(),fresh.value("ordinal").toInt());
        QVERIFY(freshIndex>=0);
        const auto freshItem="ledgerRow_"+QString::number(freshIndex);
        QTRY_VERIFY(visualItem(window->contentItem(),freshItem));
        QVERIFY(visualItem(window->contentItem(),freshItem)->property("possibleDuplicate").toBool());
        run(m,"select",{{"row",freshIndex}});
        QTRY_COMPARE(window->property("duplicateOriginKey").toString(),fresh.value("key").toString());
        QVERIFY(QMetaObject::invokeMethod(window,"openLedgerContext",Q_ARG(QVariant,freshIndex)));
        QTRY_VERIFY(!m.busy());
        auto* menu=window->findChild<QObject*>("duplicateMergeSelection");
        QVERIFY(menu && menu->property("enabled").toBool());
        QVERIFY(QMetaObject::invokeMethod(menu,"triggered"));
        QTRY_COMPARE(m.state().value("balance").toString(),QString("-10.00"));
        QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QVERIFY(m.state().value("mergedRows").toMap().contains(kept.value("key").toString()));
        QCOMPARE(m.occurrenceIndex(fresh.value("batch").toString(),fresh.value("ordinal").toInt()),-1);
        const auto keptIndex=m.occurrenceIndex(kept.value("batch").toString(),kept.value("ordinal").toInt());
        QVERIFY(keptIndex>=0);
        const auto keptItem="ledgerRow_"+QString::number(keptIndex);
        QTRY_VERIFY(visualItem(window->contentItem(),keptItem));
        QTRY_VERIFY(visualItem(window->contentItem(),keptItem)->property("mergedMark").toBool());
        QVERIFY(!visualItem(window->contentItem(),keptItem)->property("possibleDuplicate").toBool());
        run(m,"commit");
        QTRY_VERIFY(!visualItem(window->contentItem(),keptItem)->property("mergedMark").toBool());
    }
    void ledgerDuplicateViewport() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);window->resize(1200,650);
        create(m,dir.path()+"/doc");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        QByteArray records;for(int i=1;i<=60;++i)records+="D2026-02-01\nT-"+QByteArray::number(i)+"\nPOlder "+QByteArray::number(i)+"\n^\n";
        run(m,"import",{{"path",fixture(dir.path(),records)}});run(m,"commit");
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT-20\nPDownloaded again\n^\n")}});
        QVariantMap fresh,old;for(const auto& v:m.state().value("reviewQuestions").toList()[0].toMap().value("rows").toList()){const auto r=v.toMap();if(r.value("committed").toBool())old=r;else fresh=r;}
        // Earlier imports on this date put the later row below the fold.
        run(m,"query",{{"sort",0},{"descending",false}});
        QVERIFY(QMetaObject::invokeMethod(window,"showDuplicateInLedger",Q_ARG(QVariant,fresh),Q_ARG(QVariant,fresh)));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QTest::qWait(100);
        auto* ledger=visualItem(window->contentItem(),"durableLedger");QVERIFY(ledger);QVERIFY(ledger->property("contentY").toReal()>0);
        auto* merge=visualItem(window->contentItem(),"ledgerDuplicateMerge");QVERIFY(merge && merge->isEnabled());QVERIFY(QMetaObject::invokeMethod(merge,"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        const auto survivor=m.occurrenceIndex(old.value("batch").toString(),old.value("ordinal").toInt());QCOMPARE(m.state().value("selectionIndex").toInt(),survivor);
        const auto name="ledgerRow_"+QString::number(survivor);QTRY_VERIFY(visualItem(ledger,name));
        QTRY_VERIFY(visualItem(ledger,name)->y()>=ledger->property("contentY").toReal()-1);
        QTRY_VERIFY(visualItem(ledger,name)->y()+visualItem(ledger,name)->height()<=ledger->property("contentY").toReal()+ledger->height()+1);
        ledger->forceActiveFocus();QTest::keySequence(window,QKeySequence::Undo);QVERIFY(QMetaObject::invokeMethod(window->findChild<QObject*>("confirmActionUndo"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QCOMPARE(m.state().value("reviewCount").toInt(),1);
    }
    void batchReviewOutcomes() {
        for(int mode=0;mode<4;++mode){
            QTemporaryDir dir;auto gateway=std::make_unique<OutcomeGateway>();auto* fault=gateway.get();ImportModel m(std::move(gateway));create(m,dir.path()+"/doc");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
            run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT-10\nPA\n^\nD2026-02-01\nT-20\nPA\n^\n")}});run(m,"commit");run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT-10\nPB\n^\nD2026-02-01\nT-20\nPB\n^\n")}});
            QVariantList groups;for(const auto& value:m.state().value("reviewQuestions").toList()){const auto q=value.toMap();groups.push_back(QVariantMap{{"question",q.value("key")},{"generation",m.state().value("reviewGeneration")},{"selected",q.value("rows")}});}QCOMPARE(groups.size(),2);
            fault->groupFaultAction="review_batch";fault->fault=mode==0?OutcomeGateway::before:mode==2?OutcomeGateway::unknown:OutcomeGateway::after;fault->failReviewRefresh=mode==3;
            run(m,"review_batch",{{"groups",groups}},mode==1);
            if(mode==0){QVERIFY(m.state().value("active").toBool());QCOMPARE(m.state().value("balance").toString(),"-60.00");}
            if(mode==1){QCOMPARE(m.state().value("reviewCount").toInt(),0);QCOMPARE(m.state().value("balance").toString(),"-30.00");}
            if(mode>=2)QVERIFY(!m.state().value("active").toBool());
            if(mode==3)QVERIFY(m.error().contains("saved"));
            fault->fault=OutcomeGateway::none;fault->failReviewRefresh=false;fault->groupFaultAction.clear();if(m.state().value("active").toBool())run(m,"close");run(m,"open",{{"path",dir.path()+"/doc"}});QCOMPARE(m.state().value("balance").toString(),mode==0?"-60.00":"-30.00");run(m,"close");
        }
    }
    void selectedReviewMerge() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        create(m,dir.path()+"/doc");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        const QByteArray categorized="D2026-02-01\nT6000\nPRepeated deposit\nLMiscellaneous Income: Long complete category name\nMKeep categorized deposit\n^\n";
        const QByteArray uncategorized="D2026-02-01\nT6000\nPRepeated deposit\n^\n";
        run(m,"import",{{"path",fixture(dir.path(),categorized+uncategorized)}});
        QByteArray second=categorized+uncategorized;second.replace("Repeated deposit","Other export");run(m,"import",{{"path",fixture(dir.path(),second)}});
        for(const auto& item:m.state().value("importCategoryDecisions").toList()){const auto d=item.toMap();run(m,"resolve_import_categories",{{"source",d.value("source")},{"selected",d.value("names")}});}
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));QTest::qWait(100);
        QCOMPARE(m.state().value("reviewQuestions").toList().size(),1);
        auto rows=m.state().value("reviewQuestions").toList().first().toMap().value("rows").toList();QCOMPARE(rows.size(),4);
        auto* merge=visualItem(window->contentItem(),"reviewYes");QVERIFY(merge);QVERIFY(!merge->isEnabled());QVERIFY(!window->findChild<QObject*>("reviewSelectedYes"));
        for(int i:{0,1}){auto* row=visualItem(window->contentItem(),"reviewRowSelect_"+QString::number(i));QVERIFY(row);QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,row->mapToScene(QPointF(row->width()/2,row->height()/2)).toPoint());}
        QTRY_VERIFY(merge->isEnabled());QCOMPARE(merge->property("text").toString(),QString("Merge 2 selected rows…"));
        QVERIFY(QMetaObject::invokeMethod(merge,"clicked"));auto* dialog=window->findChild<QObject*>("reviewSurvivor");QVERIFY(dialog);QTRY_VERIFY(dialog->property("visible").toBool());
        const auto survivors=window->property("reviewSurvivors").value<QJSValue>().toVariant().toList();QCOMPARE(survivors.size(),2);QCOMPARE(survivors[0].toMap().value("key"),rows[0].toMap().value("key"));QCOMPARE(survivors[1].toMap().value("key"),rows[1].toMap().value("key"));
        auto* description=visualItem(window->contentItem(),"reviewKeepDescription_0");QVERIFY(description);QVERIFY(description->property("text").toString().contains("Miscellaneous Income: Long complete category name"));QVERIFY(description->property("text").toString().contains("Keep categorized deposit"));
        QVERIFY(visualItem(window->contentItem(),"reviewKeepDescription_1")->property("text").toString().contains("Uncategorized"));
        QVERIFY(visualItem(window->contentItem(),"reviewMergeImpact")->property("text").toString().contains("other 2 transactions will remain unchanged"));
        if(qEnvironmentVariableIsSet("ISPENTIT_SELECTED_MERGE_CAPTURE")){QTest::qWait(150);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_SELECTED_MERGE_CAPTURE")));}
        QVERIFY(QMetaObject::invokeMethod(dialog,"reject"));QCOMPARE(m.state().value("balance").toString(),QString("24,000.00"));
        QVERIFY(QMetaObject::invokeMethod(merge,"clicked"));QTRY_VERIFY(dialog->property("visible").toBool());QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewKeep_0"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("balance").toString(),QString("18,000.00"));
        const auto batch=rows[0].toMap().value("batch").toString();
        for(int i:{0,2,3}){const auto row=rows[i].toMap();QVERIFY(m.occurrenceIndex(row.value("batch").toString(),row.value("ordinal").toInt())>=0);}
        QVERIFY(m.occurrenceIndex(batch,rows[1].toMap().value("ordinal").toInt())<0);
        const auto kept=m.rowRecord(m.occurrenceIndex(batch,rows[0].toMap().value("ordinal").toInt()));QCOMPARE(kept.value("category").toString(),QString("Miscellaneous Income: Long complete category name"));
        run(m,"review_undo");QCOMPARE(m.state().value("balance").toString(),QString("24,000.00"));QCOMPARE(m.state().value("reviewQuestions").toList().first().toMap().value("rows").toList().size(),4);run(m,"close");
    }
    void batchReviewSurvivorSelection() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        create(m,dir.path()+"/doc");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        for(int pass=0;pass<2;++pass){const QByteArray record="D2026-02-01\nT-10\nP"+QByteArray::number(pass)+" synthetic\n^\n";run(m,"import",{{"path",fixture(dir.path(),record+record)}});}
        QCOMPARE(m.state().value("reviewCount").toInt(),1);QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));QTest::qWait(100);
        auto* group=visualItem(window->contentItem(),"reviewGroupSelect_0");QVERIFY(group);QVERIFY(!group->isVisible());
        QVERIFY(!visualItem(window->contentItem(),"selectAllMerges")->property("visible").toBool());
        for(int i=0;i<2;++i){auto* row=visualItem(window->contentItem(),"reviewRowSelect_"+QString::number(i));QVERIFY(row);QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,row->mapToScene(QPointF(row->width()/2,row->height()/2)).toPoint());}
        auto* merge=visualItem(window->contentItem(),"reviewYes");QVERIFY(merge);QTRY_VERIFY(merge->isEnabled());QCOMPARE(merge->property("text").toString(),QString("Merge 2 selected rows…"));
        QVERIFY(!visualItem(window->contentItem(),"applyReviewDecisions")->property("visible").toBool());
        const auto clickMerge=[&]{QVERIFY(QMetaObject::invokeMethod(merge,"clicked"));};
        clickMerge();auto* survivor=window->findChild<QObject*>("reviewSurvivor");QVERIFY(survivor);QTRY_VERIFY(survivor->property("visible").toBool());QCOMPARE(m.state().value("balance").toString(),"-40.00");
        QVERIFY(QMetaObject::invokeMethod(survivor,"reject"));QTRY_VERIFY(!survivor->property("visible").toBool());QCOMPARE(m.state().value("balance").toString(),"-40.00");
        clickMerge();QTRY_VERIFY(survivor->property("visible").toBool());QTRY_VERIFY(visualItem(window->contentItem(),"reviewKeep_0"));QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewKeep_0"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("balance").toString(),"-30.00");QCOMPARE(m.state().value("reviewCount").toInt(),1);
        QTRY_VERIFY(visualItem(window->contentItem(),"reviewGroupSelect_0")->isVisible());
        run(m,"review_undo");QCOMPARE(m.state().value("balance").toString(),"-40.00");run(m,"close");
    }
    void mergeCheckedPairs() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        create(m,dir.path()+"/doc");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2026-04-22\nT-15\nPSynthetic\n^\nD2026-04-22\nT-15\nPSynthetic\n^\n")}});run(m,"commit");
        run(m,"import",{{"path",fixture(dir.path(),"D2026-04-22\nT-15\nPSynthetic\n^\n")}});
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));QTest::qWait(100);
        const auto trio=m.state().value("reviewQuestions").toList();QCOMPARE(trio.size(),1);const auto trioRows=trio.first().toMap().value("rows").toList();QCOMPARE(trioRows.size(),3);
        QVERIFY(!visualItem(window->contentItem(),"reviewGroupSelect_0")->isVisible());
        QList<int> accepted,fresh;for(int i=0;i<trioRows.size();++i){if(trioRows.at(i).toMap().value("committed").toBool())accepted.push_back(i);else fresh.push_back(i);}
        QCOMPARE(accepted.size(),2);QCOMPARE(fresh.size(),1);
        const auto clickRow=[&](int index){auto* row=visualItem(window->contentItem(),"reviewRowSelect_"+QString::number(index));QVERIFY(row);QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,row->mapToScene(QPointF(row->width()/2,row->height()/2)).toPoint());};
        clickRow(accepted.first());clickRow(accepted.last());clickRow(fresh.first());
        QTRY_COMPARE(visualItem(window->contentItem(),"reviewYes")->property("text").toString(),QString("Merge 3 selected rows…"));
        QVERIFY(!visualItem(window->contentItem(),"applyReviewDecisions")->property("visible").toBool());
        clickRow(accepted.last());
        auto* pairs=visualItem(window->contentItem(),"applyReviewDecisions");QTRY_VERIFY(pairs->isVisible());QCOMPARE(pairs->property("text").toString(),QString("Apply decisions"));
        QCOMPARE(visualItem(window->contentItem(),"reviewYes")->property("text").toString(),QString("Merge 2 selected rows"));
        QVERIFY(QMetaObject::invokeMethod(pairs,"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("reviewCount").toInt(),0);QCOMPARE(m.state().value("balance").toString(),"-30.00");run(m,"close");
        QTemporaryDir pairsDir;ImportModel pairsModel(storage::document_gateway());QQmlApplicationEngine pairsEngine;pairsEngine.rootContext()->setContextProperty("workflow",&pairsModel);pairsEngine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!pairsEngine.rootObjects().isEmpty());auto* pairsWindow=qobject_cast<QQuickWindow*>(pairsEngine.rootObjects().first());QVERIFY(pairsWindow);
        create(pairsModel,pairsDir.path()+"/doc");run(pairsModel,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        const QByteArray repeated="D2026-04-22\nT35000\nPSynthetic deposit\n^\nD2026-04-22\nT35000\nPSynthetic deposit\n^\nD2026-05-15\nT6000\nPSynthetic deposit\n^\nD2026-05-15\nT6000\nPSynthetic deposit\n^\n";
        run(pairsModel,"import",{{"path",fixture(pairsDir.path(),repeated)}});run(pairsModel,"commit");
        run(pairsModel,"import",{{"path",fixture(pairsDir.path(),QByteArray(repeated).replace("PSynthetic deposit\n","PSynthetic deposit\nMLater export\n"))}});
        QVERIFY(QMetaObject::invokeMethod(visualItem(pairsWindow->contentItem(),"reviewNavigation"),"clicked"));QTest::qWait(100);
        const auto questions=pairsModel.state().value("reviewQuestions").toList();QCOMPARE(questions.size(),2);QVariantMap choices;
        for(int i=0;i<questions.size();++i){
            const auto question=questions.at(i).toMap();const auto rows=question.value("rows").toList();QCOMPARE(rows.size(),4);
            auto* include=visualItem(pairsWindow->contentItem(),"reviewGroupSelect_"+QString::number(i));QVERIFY(include);QVERIFY(!include->isVisible());
            QVariant kept,added;for(const auto& value:rows){const auto row=value.toMap();if(row.value("committed").toBool() && !kept.isValid())kept=row;else if(!row.value("committed").toBool() && !added.isValid())added=row;}
            QVERIFY(kept.isValid() && added.isValid());choices.insert(question.value("key").toString(),QVariantList{kept,added});
        }
        pairsWindow->setProperty("reviewRowChoices",choices);
        auto* mergePairs=visualItem(pairsWindow->contentItem(),"applyReviewDecisions");QTRY_VERIFY(mergePairs && mergePairs->isVisible());
        QCOMPARE(mergePairs->property("text").toString(),QString("Apply decisions"));
        QTRY_COMPARE(visualItem(pairsWindow->contentItem(),"reviewYes")->property("text").toString(),QString("Merge 2 selected rows"));
        QVERIFY(QMetaObject::invokeMethod(mergePairs,"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!pairsModel.busy(),30000);QVERIFY2(pairsModel.error().isEmpty(),qPrintable(pairsModel.error()));
        const auto remainders=pairsModel.state().value("reviewQuestions").toList();QCOMPARE(remainders.size(),2);
        for(const auto& value:remainders)QCOMPARE(value.toMap().value("rows").toList().size(),2);
        QCOMPARE(pairsModel.state().value("balance").toString(),QString("123,000.00"));
        QTRY_VERIFY(visualItem(pairsWindow->contentItem(),"reviewGroupSelect_0")->isVisible());
        QTRY_VERIFY(visualItem(pairsWindow->contentItem(),"selectAllMerges")->isVisible());
        run(pairsModel,"close");
    }
    void batchReviewWorkspace() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        create(m,dir.path()+"/doc");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        for(int pass=0;pass<2;++pass){QString bytes="!Type:Bank\n";for(int i=1;i<=40;++i)bytes+="D2026-02-01\nT-"+QString::number(i)+"\nP"+QString::number(pass)+" synthetic\n^\n";run(m,"import",{{"path",fixture(dir.path(),bytes.toUtf8())}});if(!pass)run(m,"commit");}
        QCOMPARE(m.state().value("reviewCount").toInt(),40);
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));
        auto* status=visualItem(window->contentItem(),"workspaceStatus");auto* list=visualItem(window->contentItem(),"reviewQuestions");QVERIFY(status && list);QTest::qWait(30);const auto statusPosition=status->mapToScene(QPointF());const auto listPosition=list->mapToScene(QPointF());const auto listHeight=list->height();
        const auto select=[&](int index){const auto q=m.state().value("reviewQuestions").toList().at(index).toMap();QVERIFY(QMetaObject::invokeMethod(window,"selectReviewGroup",Q_ARG(QVariant,QVariant(q)),Q_ARG(QVariant,q.value("rows"))));};
        if(qEnvironmentVariableIsSet("ISPENTIT_REVIEW_SCREENSHOT")){QTest::qWait(100);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_REVIEW_SCREENSHOT")));}
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"selectAllMerges"),"clicked"));
        QCOMPARE(window->property("reviewBatch").value<QJSValue>().toVariant().toMap().size(),40);
        QVERIFY(!visualItem(window->contentItem(),"selectAllMerges")->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"clearReviewSelection"),"clicked"));
        QTRY_COMPARE(window->property("reviewBatch").value<QJSValue>().toVariant().toMap().size(),0);
        select(0);select(1);QCOMPARE(window->property("reviewBatch").value<QJSValue>().toVariant().toMap().size(),2);
        // A read-only inspection refresh must retain group intent.
        const auto row=m.state().value("reviewQuestions").toList().at(0).toMap().value("rows").toList().at(0).toMap();run(m,"inspect",{{"batch",row.value("batch")},{"ordinal",row.value("ordinal")}});
        QCOMPARE(window->property("reviewBatch").value<QJSValue>().toVariant().toMap().size(),2);
        QVERIFY(QMetaObject::invokeMethod(list,"positionViewAtIndex",Q_ARG(int,10),Q_ARG(int,0)));QTest::qWait(50);
        int anchorIndex=-1;QVERIFY(QMetaObject::invokeMethod(list,"indexAt",Q_RETURN_ARG(int,anchorIndex),Q_ARG(qreal,1),Q_ARG(qreal,list->property("contentY").toDouble()+1)));QVERIFY(anchorIndex>=2);const auto anchorKey=m.state().value("reviewQuestions").toList().at(anchorIndex).toMap().value("key");
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"applyReviewDecisions"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));QCOMPARE(m.state().value("reviewCount").toInt(),38);QCOMPARE(m.state().value("balance").toString(),"-1,637.00");
        QTest::qWait(50);int restoredIndex=-1;QVERIFY(QMetaObject::invokeMethod(list,"indexAt",Q_RETURN_ARG(int,restoredIndex),Q_ARG(qreal,1),Q_ARG(qreal,list->property("contentY").toDouble()+1)));QVERIFY(restoredIndex>=0);QCOMPARE(m.state().value("reviewQuestions").toList().at(restoredIndex).toMap().value("key"),anchorKey);
        QTRY_COMPARE(status->mapToScene(QPointF()),statusPosition);QCOMPARE(list->mapToScene(QPointF()),listPosition);QCOMPARE(list->height(),listHeight);
        if(qEnvironmentVariableIsSet("ISPENTIT_TEST_DIAGNOSTICS")){const auto observed=diagnostics::Collector::instance().snapshot();QCOMPARE(observed.latest.action,diagnostics::Action::review_batch);QCOMPARE(observed.latest.persistence,diagnostics::Persistence::confirmed_saved);qInfo()<<"Batch UI worker_us"<<observed.latest.ended-observed.latest.started<<"delivery_us"<<observed.latest.delivered-observed.latest.ended;}
        run(m,"review_undo");QCOMPARE(m.state().value("reviewCount").toInt(),40);QCOMPARE(m.state().value("balance").toString(),"-1,640.00");
        select(0);QVERIFY(QMetaObject::invokeMethod(window->findChild<QObject*>("reviewSheet"),"close"));QTRY_COMPARE(window->property("reviewBatch").value<QJSValue>().toVariant().toMap().size(),0);
        run(m,"review_batch",{{"groups",QVariantList{}}},false);QVERIFY(!m.error().isEmpty());QCOMPARE(status->mapToScene(QPointF()),statusPosition);
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"rulesNavigation"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY(status->isVisible());QCOMPARE(status->mapToScene(QPointF()),statusPosition);
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));select(0);run(m,"commit",{{"ignoreWarnings",true}});QTRY_COMPARE(window->property("reviewBatch").value<QJSValue>().toVariant().toMap().size(),0);
        run(m,"close");
    }
    void applyMixedReviewDecisions() {
        QTemporaryDir dir;
        ImportModel model(storage::document_gateway());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("workflow",&model);
        engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
        QVERIFY(window);
        window->resize(1100,760);
        const auto item=[&](const QString& name){return visualItem(window->contentItem(),name);};
        const auto click=[&](QQuickItem* button){
            QSignalSpy clicked(button,SIGNAL(clicked()));
            QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,button->mapToScene(button->boundingRect().center()).toPoint());
            QCOMPARE(clicked.size(),1);
        };
        create(model,dir.path()+"/doc");
        run(model,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(model,"automatic_review_settings",{{"kind","merge"},{"enabled",false}});
        run(model,"automatic_review_settings",{{"kind","link"},{"enabled",false}});
        run(model,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT-15\nPOld purchase\n^\n")}});
        run(model,"commit");
        run(model,"create_account",{{"id","2"},{"name","Savings"},{"currency","CAD"},{"date","2026-01-01"}});
        run(model,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(model,"import",{{"path",fixture(dir.path(),"D2026-03-01\nT10\nPDeposit\n^\n")}});
        run(model,"select_account",{{"id","1"}});
        run(model,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT-15\nPNew purchase\n^\nD2026-03-01\nT-10\nPPayment\n^\n")}});
        QCOMPARE(model.state().value("reviewCount").toInt(),2);
        const auto questions=model.state().value("reviewQuestions").toList();
        QVariant merge,link;
        for(const auto& value:questions){
            const auto q=value.toMap();
            if(q.value("kind").toString()=="same")merge=value;
            if(q.value("kind").toString()=="link")link=value;
        }
        QVERIFY(merge.isValid() && link.isValid());
        QVERIFY(QMetaObject::invokeMethod(item("reviewNavigation"),"clicked"));
        auto* apply=item("applyReviewDecisions");
        auto* clear=item("clearReviewSelection");
        QVERIFY(apply && clear);
        const auto stageMerge=[&]{
            QVERIFY(QMetaObject::invokeMethod(window,"selectReviewGroup",Q_ARG(QVariant,merge),Q_ARG(QVariant,merge.toMap().value("rows"))));
        };
        stageMerge();
        for(const auto width:{1100,720}){
            window->resize(width,760);
            QTRY_VERIFY(apply->isVisible() && clear->isVisible());
            QTRY_VERIFY(apply->mapToScene(QPointF()).x()<clear->mapToScene(QPointF()).x());
            QTRY_COMPARE(apply->mapToScene(QPointF()).y(),clear->mapToScene(QPointF()).y());
            const QRectF windowBounds(0,0,width,760);
            QTRY_VERIFY(windowBounds.contains(apply->mapRectToScene(apply->boundingRect())) &&
                        windowBounds.contains(clear->mapRectToScene(clear->boundingRect())));
        }
        click(clear);
        QTRY_VERIFY(!apply->isVisible() && !clear->isVisible());
        QVERIFY(QMetaObject::invokeMethod(window,"reconcileReviewDecisions"));
        QTRY_VERIFY(!apply->isVisible());
        QCOMPARE(model.state().value("balance").toString(),QString("-40.00"));
        stageMerge();
        QVERIFY(QMetaObject::invokeMethod(window,"selectReviewLink",Q_ARG(QVariant,link.toMap().value("key")),Q_ARG(QVariant,QVariant(1))));
        auto* summary=item("reviewDecisionSummary");
        QVERIFY(summary);
        QTRY_VERIFY(summary->property("text").toString().contains("1 merge, 1 link"));
        QTest::qWait(100); // Let the header lay out the newly visible controls before hit testing.
        const QRectF windowBounds(0,0,window->width(),window->height());
        QTRY_VERIFY(apply->width()>0 && apply->height()>0 &&
                    windowBounds.contains(apply->mapRectToScene(apply->boundingRect())));
        click(apply);
        QTRY_VERIFY_WITH_TIMEOUT(!model.busy(),30000);
        QVERIFY2(model.error().isEmpty(),qPrintable(model.error()));
        QTRY_COMPARE(model.state().value("reviewCount").toInt(),0);
        QCOMPARE(model.state().value("balance").toString(),QString("-25.00"));
        QCOMPARE(model.state().value("mergedRows").toMap().size(),1);
        QCOMPARE(model.state().value("linkedRows").toMap().size(),2);
        run(model,"review_undo");
        QCOMPARE(model.state().value("reviewCount").toInt(),2);
        QCOMPARE(model.state().value("balance").toString(),QString("-40.00"));
        QVERIFY(model.state().value("mergedRows").toMap().isEmpty());
        QVERIFY(model.state().value("linkedRows").toMap().isEmpty());
        run(model,"redo_action",model.state().value("actionRedo").toMap());
        QCOMPARE(model.state().value("reviewCount").toInt(),0);
        QCOMPARE(model.state().value("balance").toString(),QString("-25.00"));
        QCOMPARE(model.state().value("mergedRows").toMap().size(),1);
        QCOMPARE(model.state().value("linkedRows").toMap().size(),2);
    }
    void unifiedReviewSheet() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        create(m,dir.path()+"/doc");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT-10\nPFirst\n^\n")}});run(m,"commit");
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT-10\nPSecond\n^\n")}});
        QCOMPARE(window->property("currentPage").toString(),"ledger");
        QCOMPARE(m.state().value("reviewCount").toInt(),1);const auto question=m.state().value("reviewQuestions").toList().at(0).toMap();const auto rows=question.value("rows").toList();QCOMPARE(rows.size(),2);
        auto* button=visualItem(window->contentItem(),"reviewNavigation");QVERIFY(button && button->isVisible());QVERIFY(QMetaObject::invokeMethod(button,"clicked"));
        auto* dialog=window->findChild<QObject*>("reviewSheet");QVERIFY(dialog);QTRY_VERIFY(dialog->property("visible").toBool());
        if(qEnvironmentVariableIsSet("ISPENTIT_REVIEW_WORKSPACE_CAPTURE")){QTest::qWait(150);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_REVIEW_WORKSPACE_CAPTURE")));}
        QVERIFY(QMetaObject::invokeMethod(window,"selectReviewGroup",Q_ARG(QVariant,QVariant(question)),Q_ARG(QVariant,question.value("rows"))));
        QCOMPARE(window->property("reviewBatch").value<QJSValue>().toVariant().toMap().size(),1);
        run(m,"query",{{"filter","payee:no-such-row"}});QCOMPARE(m.rowCount(),0);
        QVERIFY(QMetaObject::invokeMethod(window,"inspectReviewTransaction",Q_ARG(QVariant,rows.last()),Q_ARG(QVariant,false)));
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QCOMPARE(window->property("currentPage").toString(),"ledger");
        QVERIFY(window->property("editorClosed").toBool());
        QVERIFY(m.state().value("filter").toString().isEmpty());QCOMPARE(m.state().value("reviewCount").toInt(),1);
        QCOMPARE(window->property("reviewBatch").value<QJSValue>().toVariant().toMap().size(),1);
        const auto inspected=rows.last().toMap();const auto shown=m.occurrenceIndex(inspected.value("batch").toString(),inspected.value("ordinal").toInt());
        QVERIFY(shown>=0);QCOMPARE(m.state().value("selectionIndex").toInt(),shown);
        auto* ledger=visualItem(window->contentItem(),"durableLedger");QVERIFY(ledger);
        const auto rowName="ledgerRow_"+QString::number(shown);QTRY_VERIFY(visualItem(ledger,rowName));
        QTRY_VERIFY(visualItem(ledger,rowName)->y()>=ledger->property("contentY").toReal()-1);
        QTRY_VERIFY(visualItem(ledger,rowName)->y()+visualItem(ledger,rowName)->height()<=ledger->property("contentY").toReal()+ledger->height()+1);
        auto* editor=visualItem(window->contentItem(),"transactionEditor");QVERIFY(!editor || !editor->isVisible());
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"navigationBack"),"clicked"));
        QTRY_COMPARE(window->property("currentPage").toString(),"review");QTRY_VERIFY(dialog->property("visible").toBool());
        QCOMPARE(window->property("reviewBatch").value<QJSValue>().toVariant().toMap().size(),1);
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"rulesNavigation"),"clicked"));
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QCOMPARE(window->property("currentPage").toString(),"rules");
        QTRY_COMPARE(window->property("reviewBatch").value<QJSValue>().toVariant().toMap().size(),0);
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));
        QTRY_COMPARE(window->property("currentPage").toString(),"review");
        QVERIFY(QMetaObject::invokeMethod(dialog,"close"));
        const auto row=rows.last().toMap();run(m,"inspect",{{"batch",row.value("batch")},{"ordinal",row.value("ordinal")}});QCOMPARE(m.state().value("reviewCount").toInt(),1);
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"commitImport"),"clicked"));QTRY_VERIFY(window->findChild<QObject*>("acceptanceDialog")->property("visible").toBool());QCOMPARE(m.state().value("reviewCount").toInt(),1);
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"returnToReview"),"clicked"));QTRY_VERIFY(dialog->property("visible").toBool());
        QTRY_VERIFY(visualItem(window->contentItem(),"reviewYes"));QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewYes"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));QCOMPARE(m.state().value("reviewCount").toInt(),0);QCOMPARE(m.state().value("balance").toString(),"-10.00");
        QVERIFY(!visualItem(window->contentItem(),"reviewUndo"));visualItem(window->contentItem(),"reviewQuestions")->forceActiveFocus();QTest::keySequence(window,QKeySequence::Undo);QVERIFY(QMetaObject::invokeMethod(window->findChild<QObject*>("confirmActionUndo"),"clicked"));QTRY_COMPARE(m.state().value("reviewCount").toInt(),1);
        QTRY_VERIFY(visualItem(window->contentItem(),"reviewNo"));QCOMPARE(visualItem(window->contentItem(),"reviewNo")->property("text").toString(),QString("Keep separate"));QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNo"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));QCOMPARE(m.state().value("reviewCount").toInt(),0);QCOMPARE(m.state().value("balance").toString(),"-20.00");
        QVERIFY(QMetaObject::invokeMethod(dialog,"close"));run(m,"close");run(m,"open",{{"path",dir.path()+"/doc"}});QCOMPARE(m.state().value("reviewCount").toInt(),0);
    }
    void linkExclusions() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        create(m,dir.path()+"/doc");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT-10\nPTax\n^\n")}});
        run(m,"create_account",{{"id","2"},{"name","Savings"},{"currency","CAD"},{"date","2026-01-01"}});run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-03\nT10\nPCRA\n^\n")}});QCOMPARE(m.state().value("reviewCount").toInt(),1);
        const QVariantMap rule{{"identity","test-exclusion"},{"field","payee"},{"expression","cra"},{"account","0"},{"regex",false}};
        run(m,"link_exclusion_preview",rule);QCOMPARE(m.state().value("linkExclusionPreview").toMap().value("comparisons").toList().size(),1);QCOMPARE(m.state().value("reviewCount").toInt(),1);
        run(m,"link_exclusion_save");QCOMPARE(m.state().value("reviewCount").toInt(),0);QCOMPARE(m.state().value("linkExclusions").toList().size(),1);
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"rulesNavigation"),"clicked"));QTRY_COMPARE(window->property("currentPage").toString(),"rules");QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
        auto removed=rule;removed["removed"]=true;run(m,"link_exclusion_preview",removed);QCOMPARE(m.state().value("linkExclusionPreview").toMap().value("comparisons").toList().size(),1);run(m,"link_exclusion_save");QCOMPARE(m.state().value("reviewCount").toInt(),1);
        run(m,"close");run(m,"open",{{"path",dir.path()+"/doc"}});QCOMPARE(m.state().value("reviewCount").toInt(),1);
    }
    void reviewMultipleLinkCandidates_data() {
        QTest::addColumn<QString>("firstDate");
        QTest::addColumn<QString>("secondDate");
        QTest::addColumn<bool>("ambiguousSplits");
        QTest::addColumn<bool>("preselected");
        QTest::newRow("unique-date-and-split")<<"2026-02-01"<<"2026-02-02"<<false<<true;
        QTest::newRow("no-exact-date")<<"2026-02-02"<<"2026-02-03"<<false<<false;
        QTest::newRow("tied-date")<<"2026-02-01"<<"2026-02-01"<<false<<false;
        QTest::newRow("ambiguous-split")<<"2026-02-01"<<"2026-02-02"<<true<<true;
    }
    void reviewMultipleLinkCandidates() {
        QFETCH(QString,firstDate);QFETCH(QString,secondDate);QFETCH(bool,ambiguousSplits);
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        create(m,dir.path()+"/doc");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"create_account",{{"id","2"},{"name","Savings"},{"currency","CAD"},{"date","2026-01-01"}});
        run(m,"import",{{"path",fixture(dir.path(),("D"+firstDate+"\nT9\nPFirst\nS\n$-1\nS\n$10\n^\nD"+secondDate+(ambiguousSplits?"\nT8\nPSecond\nS\n$10\nS\n$10\nS\n$-12\n^\n":"\nT8\nPSecond\nS\n$10\nS\n$-2\n^\n")+"D2026-03-01\nT30\nPAnother incoming\n^\n").toUtf8())}});
        run(m,"commit");run(m,"select_account",{{"id","1"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT-10\nPOutgoing\n^\nD2026-03-01\nT-30\nPAnother transfer\n^\n")}});
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));
        QTRY_VERIFY(visualItem(window->contentItem(),"reviewLinkCandidate_2"));
        auto* card=visualItem(window->contentItem(),"reviewLinkCandidate_2");
        while(card && !card->property("counterpart").isValid())card=card->parentItem();
        QVERIFY(card);
        const auto reviewItem=[&](const QString& name){
            auto* current=visualItem(window->contentItem(),"reviewLinkCandidate_2");
            while(current && !current->property("counterpart").isValid())current=current->parentItem();
            return current?visualItem(current,name):nullptr;
        };
        QCOMPARE(reviewItem("reviewLinkCandidate_1")->property("checked").toBool(),false);
        QVERIFY(!reviewItem("reviewLinkCandidate_2")->property("checked").toBool());
        QCOMPARE(reviewItem("reviewYes")->isEnabled(),false);
        QTRY_VERIFY(reviewItem("reviewSplit_1"));
        QVERIFY(QMetaObject::invokeMethod(reviewItem("reviewLinkCandidate_2"),"clicked"));
        QTRY_VERIFY(reviewItem("reviewYes")->isEnabled());
        QVERIFY(reviewItem("reviewLinkCandidate_2")->property("checked").toBool());
        QVERIFY(!reviewItem("reviewLinkCandidate_1")->property("checked").toBool());
        QTRY_VERIFY(reviewItem("reviewSplit_2")->isVisible());
        QCOMPARE(reviewItem("reviewSplit_2")->property("currentIndex").toInt(),ambiguousSplits?-1:0);
        if(ambiguousSplits){QCOMPARE(reviewItem("reviewSplit_2")->property("displayText").toString(),QString("Select split"));return;}
        QVERIFY(!reviewItem("reviewSplit_1")->isVisible());
        auto* split=reviewItem("reviewSplit_2");
        QVERIFY(QMetaObject::invokeMethod(split,"activated",Q_ARG(int,1)));
        QCOMPARE(split->property("currentIndex").toInt(),1);
        QVERIFY(QMetaObject::invokeMethod(reviewItem("reviewLinkCandidate_1"),"clicked"));
        QCOMPARE(reviewItem("reviewSplit_1")->property("currentIndex").toInt(),1);
        QVERIFY(QMetaObject::invokeMethod(reviewItem("reviewLinkCandidate_2"),"clicked"));
        QCOMPARE(reviewItem("reviewSplit_2")->property("currentIndex").toInt(),0);
        if(qEnvironmentVariableIsSet("ISPENTIT_REVIEW_SELECTION_CAPTURE")){QTest::qWait(150);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_REVIEW_SELECTION_CAPTURE")));}
        QVariantList linkedRows;
        for(const auto& value:m.state().value("reviewQuestions").toList())if(value.toMap().value("rows").toList().size()>2)linkedRows=value.toMap().value("rows").toList();
        QCOMPARE(linkedRows.size(),3);
        QVERIFY(QMetaObject::invokeMethod(reviewItem("reviewYes"),"clicked"));
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        // Both editor endpoints use the actual relationship, including the accepted
        // imported split whose stored category is still empty.
        for(const int index:{0,2}) {
            const auto row=linkedRows[index].toMap();
            run(m,"select_account",{{"id",row.value("account")}});
            run(m,"inspect",{{"batch",row.value("batch")},{"ordinal",row.value("ordinal")}});
            const auto splits=selected(m).value("draft").toMap().value("splits").toList();
            const auto transfer=splits.first().toMap();
            QCOMPARE(transfer.value("categoryDisplay").toString(),index==0?QString("Savings [Account]"):QString("Synthetic test [Account]"));
            QVERIFY(transfer.value("transferAmount").toBool());
            QCOMPARE(transfer.value("category").toString(),row.value("splits").toList().first().toMap().value("category").toString());
            if(index==2){
                QVERIFY(QMetaObject::invokeMethod(window,"navigate",Q_ARG(QVariant,QVariant("ledger"))));
                QTRY_VERIFY(visualItem(window->contentItem(),"splitCategory_0"));
                QCOMPARE(visualItem(window->contentItem(),"splitCategory_0")->property("text").toString(),QString("Synthetic test [Account]"));
                QVERIFY(!visualItem(window->contentItem(),"splitRemainder_0")->isVisible());
                if(qEnvironmentVariableIsSet("ISPENTIT_TRANSFER_EDITOR_CAPTURE")){QTest::qWait(100);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_TRANSFER_EDITOR_CAPTURE")));}
            }
        }
    }
    void reviewLinkCardButtons() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        run(m,"create",{{"path",dir.path()+"/doc"},{"protected",false},{"name","Checking"},{"currency","CAD"},{"defaultCategories",true}});run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"create_account",{{"id","2"},{"name","Visa"},{"currency","CAD"},{"date","2026-01-01"}});run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});run(m,"select_account",{{"id","1"}});
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-01-01\nT-100.00\nPCard payment\nL[Visa]\n^\n")}});
        QCOMPARE(m.state().value("reviewCount").toInt(),1);
        const auto waiting=m.state().value("reviewQuestions").toList().first().toMap();
        QCOMPARE(waiting.value("rows").toList().size(),1);QVERIFY(!waiting.value("waitingLink").toString().isEmpty());
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));QTRY_COMPARE(window->property("currentPage").toString(),"review");
        QTRY_VERIFY(visualItem(window->contentItem(),"acceptMissingMatch"));QVERIFY(visualItem(window->contentItem(),"acceptMissingMatch")->isVisible());
        auto* noExclusion=visualItem(window->contentItem(),"hideLinkSuggestions");QVERIFY(!noExclusion || !noExclusion->isVisible());
        auto* absent=visualItem(window->contentItem(),"reviewNo");QVERIFY(!absent || !absent->isVisible());
        run(m,"select_account",{{"id","2"}});
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-01-03\nT100.00\nPReceipt\nL[Checking]\n^\n")}});
        QCOMPARE(m.state().value("reviewCount").toInt(),1);
        const auto paired=m.state().value("reviewQuestions").toList().first().toMap();
        QVERIFY(paired.value("rows").toList().size()>1);QVERIFY(!paired.value("waitingLink").toString().isEmpty());
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));QTRY_COMPARE(window->property("currentPage").toString(),"review");
        QTRY_VERIFY(visualItem(window->contentItem(),"reviewLinkCandidate_1") && visualItem(window->contentItem(),"reviewLinkCandidate_1")->isVisible());
        QTRY_VERIFY(visualItem(window->contentItem(),"reviewNo") && visualItem(window->contentItem(),"reviewNo")->isVisible());
        QCOMPARE(visualItem(window->contentItem(),"reviewNo")->property("text").toString(),QString("Not this transfer"));
        QTRY_VERIFY(visualItem(window->contentItem(),"hideLinkSuggestions") && visualItem(window->contentItem(),"hideLinkSuggestions")->isVisible());
        auto* hidden=visualItem(window->contentItem(),"acceptMissingMatch");QVERIFY(!hidden || !hidden->isVisible());
    }
    void reviewAcceptWithoutBankMatch() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        window->resize(1300,900);
        create(m,dir.path()+"/doc");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"create_account",{{"id","2"},{"name","Savings"},{"currency","CAD"},{"date","2026-01-01"}});run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"create_account",{{"id","3"},{"name","Cash"},{"currency","CAD"},{"date","2026-01-01"}});run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"select_account",{{"id","1"}});
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-02-01\nT-10.00\nPOne\nL[Savings]\n^\nD2026-02-02\nT20.00\nPTwo\nL[Savings]\n^\nD2026-02-03\nT-30.00\nPThree\nL[Cash]\n^\n")}});
        QCOMPARE(m.state().value("reviewCount").toInt(),3);
        const auto balance=m.state().value("balance");
        const auto item=[&](const char* name){return visualItem(window->contentItem(),QString::fromLatin1(name));};
        const auto click=[&](QQuickItem* control){QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,control->mapToScene({control->width()/2,control->height()/2}).toPoint());};
        const auto decisions=[&]{return window->property("reviewLinkChoices").value<QJSValue>().toVariant().toMap();};
        QVERIFY(QMetaObject::invokeMethod(item("reviewNavigation"),"clicked"));
        QTRY_VERIFY(item("acceptMissingMatch") && item("acceptMissingMatch")->isVisible());
        QVERIFY(!item("acceptMissingMatch")->property("checked").toBool());
        QVERIFY(!item("applyReviewDecisions")->isVisible());
        click(item("acceptMissingMatch"));QTRY_COMPARE(decisions().size(),1);
        click(item("acceptMissingMatch"));QTRY_VERIFY(decisions().isEmpty());
        auto* account=item("waitingTransferAccount");QVERIFY(account);
        QCOMPARE(account->property("count").toInt(),2);
        const auto accounts=window->property("waitingTransferAccounts").value<QJSValue>().toVariant().toList();
        const int savings=accounts.front().toMap().value("id").toString()=="2"?0:1;
        account->setProperty("currentIndex",savings);
        click(item("selectWaitingTransfers"));QTRY_COMPARE(decisions().size(),2);
        QCOMPARE(item("reviewDecisionSummary")->property("text").toString(),QString("2 without bank match"));
        for(const auto& decision:decisions())QCOMPARE(decision.toMap().value("account").toString(),QString("2"));
        click(item("selectWaitingTransfers"));QTRY_VERIFY(decisions().isEmpty());
        click(item("selectWaitingTransfers"));QTRY_COMPARE(decisions().size(),2);
        QCOMPARE(m.state().value("reviewCount").toInt(),3);
        auto* apply=item("applyReviewDecisions");
        QVERIFY(apply);
        QTest::qWait(100); // The last selection made the header controls visible.
        const QRectF windowBounds(0,0,window->width(),window->height());
        QTRY_VERIFY(apply->isVisible() && apply->isEnabled() && apply->width()>0 && apply->height()>0 &&
                    windowBounds.contains(apply->mapRectToScene(apply->boundingRect())));
        click(apply);QTRY_COMPARE(m.state().value("reviewCount").toInt(),1);
        QCOMPARE(m.state().value("reviewQuestions").toList().front().toMap().value("waitingAccount").toString(),QString("3"));
        QCOMPARE(m.state().value("balance"),balance);
        run(m,"review_undo");QTRY_COMPARE(m.state().value("reviewCount").toInt(),3);
        QTRY_VERIFY(decisions().isEmpty());
    }
    void bankMatchOptionalSettings() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        window->resize(1300,900);
        const auto item=[&](const char* name){return visualItem(window->contentItem(),QString::fromLatin1(name));};
        const auto path=dir.path()+"/doc";
        create(m,path);run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"create_account",{{"id","2"},{"name","Savings"},{"currency","CAD"},{"date","2026-01-01"}});run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        const QString cashName="Household Cash Reserve for Travel and Shared Expenses";
        run(m,"create_account",{{"id","3"},{"name",cashName},{"currency","CAD"},{"date","2026-01-01"}});run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"select_account",{{"id","1"}});
        const auto statement="!Type:Bank\n"
                             "D2026-02-01\nT-10.00\nPPayment\nL[Savings]\n^\n"
                             "D2026-02-10\nT20.00\nPWithdrawal\nL[Savings]\n^\n"
                             "D2026-02-11\nT-30.00\nPCash withdrawal\nL["+cashName.toUtf8()+"]\n^\n";
        run(m,"import",{{"path",fixture(dir.path(),statement)}});
        const auto count=[&]{return m.state().value("reviewCount").toInt();};
        const auto warnings=[&]{return m.state().value("acceptanceWarnings").toList();};
        QCOMPARE(count(),3);QCOMPARE(warnings().size(),3);
        const auto newTransactions=m.state().value("newTransactions");
        const auto undo=m.state().value("actionUndo");
        QVERIFY(QMetaObject::invokeMethod(item("sidebarSettings"),"clicked"));
        QTRY_VERIFY(item("bankMatchAccount") && item("bankMatchAccount")->isVisible());
        auto* picker=item("bankMatchAccount");
        picker->setProperty("currentIndex",2);
        QCOMPARE(picker->property("currentText").toString(),cashName);
        const QFontMetricsF metrics(picker->property("font").value<QFont>());
        QTRY_VERIFY(picker->property("availableWidth").toReal()>=metrics.horizontalAdvance(cashName));
        picker->setProperty("currentIndex",1);
        QCOMPARE(picker->property("currentValue").toString(),QString("2"));
        QVERIFY(QMetaObject::invokeMethod(item("addBankMatchOptional"),"clicked"));
        QTRY_COMPARE(count(),1);QCOMPARE(warnings().size(),1);
        QCOMPARE(warnings().front().toMap().value("account").toString(),QString("3"));
        QCOMPARE(m.state().value("newTransactions"),newTransactions);QCOMPARE(m.state().value("actionUndo"),undo);
        QTRY_VERIFY(item("removeBankMatchOptional_2") && item("removeBankMatchOptional_2")->isVisible());

        run(m,"select_account",{{"id","2"}});
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-02-02\nT10.00\nPBank receipt\n^\n")}});
        QCOMPARE(count(),2);QCOMPARE(warnings().size(),2);
        run(m,"close");run(m,"open",{{"path",path}});QCOMPARE(count(),2);QCOMPARE(warnings().size(),2);
        run(m,"bank_match_account_settings",{{"account","3"},{"optional",true}});
        QCOMPARE(count(),1);QCOMPARE(warnings().size(),1);
        QCOMPARE(warnings().front().toMap().value("account").toString(),QString("2"));
        const auto candidate=m.state().value("reviewQuestions").toList().front().toMap();
        QCOMPARE(candidate.value("rows").toList().size(),2);
        run(m,"commit",{},false);QVERIFY(m.state().value("newTransactions").toInt()>0);
        run(m,"review_answer",{{"question",candidate.value("key")},{"generation",m.state().value("reviewGeneration")},
                {"answer","link"},{"onlyThisPair",true},{"selected",candidate.value("rows")}});
        QCOMPARE(count(),0);QVERIFY(warnings().isEmpty());
        QVERIFY(QMetaObject::invokeMethod(window,"requestCommit"));
        QTRY_COMPARE(m.state().value("newTransactions").toInt(),0);
        QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("committed").toString(),QString("-20.00"));
        run(m,"undo_action",m.state().value("actionUndo").toMap());
        QCOMPARE(count(),0);QVERIFY(warnings().isEmpty());QVERIFY(m.state().value("newTransactions").toInt()>0);
        QVERIFY(m.state().value("canRedoAction").toBool());
        QVERIFY(QMetaObject::invokeMethod(item("sidebarSettings"),"clicked"));
        QTRY_VERIFY(item("removeBankMatchOptional_2"));
        QVERIFY(QMetaObject::invokeMethod(item("removeBankMatchOptional_2"),"clicked"));
        QTRY_COMPARE(count(),1);QCOMPARE(warnings().size(),1);
        QVERIFY(!m.state().value("canRedoAction").toBool());QVERIFY(m.state().value("canUndoAction").toBool());
        run(m,"bank_match_account_settings",{{"account","2"},{"optional",true}});
        run(m,"commit");
        run(m,"select_account",{{"id","2"}});
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-02-12\nT-20.00\nPLate bank transaction\n^\n")}});
        QCOMPARE(count(),1);
        QCOMPARE(m.state().value("reviewQuestions").toList().front().toMap().value("rows").toList().size(),2);
    }
    void bankMatchOptionalFileScope() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        const auto path=dir.path()+"/doc", replacement=dir.path()+"/replacement", backup=dir.path()+"/older-backup";
        const QVariantMap account{{"id","2"},{"name","Savings"},{"currency","CAD"},{"date","2026-01-01"}};
        const auto listed=[&]{
            for(const auto& item:m.state().value("accounts").toList())
                if(item.toMap().value("id").toString()=="2")return item.toMap().value("bankMatchOptional").toBool();
            return false;
        };
        create(m,path);run(m,"close");
        QVERIFY(QFile::copy(path,backup));
        run(m,"open",{{"path",path}});run(m,"create_account",account);
        run(m,"bank_match_account_settings",{{"account","2"},{"optional",true}});QVERIFY(listed());
        run(m,"rename_account",{{"name","Renamed savings"}});QVERIFY(listed());
        run(m,"change_password",{{"password","test-password"},{"confirmation","test-password"}});
        run(m,"close");run(m,"unlock",{{"path",path},{"password","test-password"}});QVERIFY(listed());
        run(m,"close");
        create(m,replacement);run(m,"create_account",account);QVERIFY(!listed());run(m,"close");
        QVERIFY(QFile::rename(path,dir.path()+"/original"));QVERIFY(QFile::rename(replacement,path));
        run(m,"open",{{"path",path}});QVERIFY(!listed());
        run(m,"close");QVERIFY(QFile::rename(path,replacement));QVERIFY(QFile::rename(backup,path));
        run(m,"open",{{"path",path}});
        auto newAccount=account;newAccount["name"]="Cash";run(m,"create_account",newAccount);
        run(m,"close");run(m,"open",{{"path",path}});QVERIFY(!listed());
    }
    void reviewLinkSelected() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        const auto linkQuestions=[&]{
            QVariantList out;const auto questions=m.state().value("reviewQuestions").toList();
            for(const auto& item:questions){const auto question=item.toMap();if(question.value("kind").toString()=="link" && question.value("rows").toList().size()>1)out.push_back(question);}
            return out;
        };
        const auto choices=[&]{return window->property("reviewLinkChoices").value<QJSValue>().toVariant().toMap();};
        const auto chosenIds=[&]{
            QSet<QString> out;const auto questions=linkQuestions();const auto selected=choices();
            for(auto it=selected.cbegin();it!=selected.cend();++it){
                const auto index=it.value().toMap().value("index").toInt();
                const auto found=std::find_if(questions.cbegin(),questions.cend(),[&](const auto& value){return value.toMap().value("key").toString()==it.key();});
                if(found==questions.cend())continue;
                const auto rows=found->toMap().value("rows").toList();
                if(index<1 || index>=rows.size())continue;
                const auto id=[&](int row){const auto value=rows.at(row).toMap();return value.value("batch").toString()+":"+value.value("ordinal").toString();};
                out.insert(id(0));out.insert(id(index));
            }
            return out;
        };
        create(m,dir.path()+"/doc");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"create_account",{{"id","2"},{"name","Savings"},{"currency","CAD"},{"date","2026-01-01"}});run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-02-01\nT10.00\nPDeposit one\n^\nD2026-02-01\nT10.00\nPDeposit two\n^\n")}});
        run(m,"select_account",{{"id","1"}});
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-02-01\nT-10.00\nPPayment one\n^\nD2026-02-01\nT-10.00\nPPayment two\n^\n")}});
        QCOMPARE(linkQuestions().size(),2);
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));QTRY_COMPARE(window->property("currentPage").toString(),"review");
        auto* linkSelected=window->findChild<QQuickItem*>("applyReviewDecisions");QVERIFY(linkSelected);QVERIFY(!linkSelected->isVisible());
        const auto first=linkQuestions().first().toMap();
        QVERIFY(QMetaObject::invokeMethod(window,"selectReviewLink",Q_ARG(QVariant,first.value("key")),Q_ARG(QVariant,QVariant(1))));
        QCOMPARE(choices().size(),2);
        QCOMPARE(chosenIds().size(),4);
        QTRY_VERIFY(linkSelected->isVisible());
        QString autoKey;int autoIndex=-1;
        const auto staged=choices();
        for(auto it=staged.cbegin();it!=staged.cend();++it)if(it.value().toMap().value("auto").toBool()){autoKey=it.key();autoIndex=it.value().toMap().value("index").toInt();}
        QVERIFY(!autoKey.isEmpty());
        QVERIFY(QMetaObject::invokeMethod(linkSelected,"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(linkQuestions().size(),0);QTRY_COMPARE(choices().size(),0);
        QCOMPARE(window->property("workspaceFeedback").toString(),QString("Linked 2 pairs. Undo reverses them together."));
        visualItem(window->contentItem(),"reviewQuestions")->forceActiveFocus();QTest::keySequence(window,QKeySequence::Undo);
        QTRY_COMPARE_WITH_TIMEOUT(linkQuestions().size(),2,30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));QTRY_COMPARE(choices().size(),0);
        QVERIFY(QMetaObject::invokeMethod(window,"selectReviewLink",Q_ARG(QVariant,first.value("key")),Q_ARG(QVariant,QVariant(1))));
        QCOMPARE(choices().size(),2);
        QVERIFY(QMetaObject::invokeMethod(window,"selectReviewLink",Q_ARG(QVariant,autoKey),Q_ARG(QVariant,autoIndex)));
        QCOMPARE(choices().size(),2);QCOMPARE(choices().value(autoKey).toMap().value("action").toString(),QString("not_linked"));QTRY_VERIFY(linkSelected->isVisible());
        QVERIFY(QMetaObject::invokeMethod(linkSelected,"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(linkQuestions().size(),0);QCOMPARE(window->property("workspaceFeedback").toString(),QString("Transfer decisions saved. Undo reverses them together."));
        run(m,"close");
        create(m,dir.path()+"/three");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"create_account",{{"id","2"},{"name","Savings"},{"currency","CAD"},{"date","2026-01-01"}});run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-03-01\nT10.00\nPDeposit one\n^\nD2026-03-01\nT10.00\nPDeposit two\n^\n")}});
        run(m,"select_account",{{"id","1"}});
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-03-01\nT-10.00\nPPayment one\n^\nD2026-03-01\nT-10.00\nPPayment two\n^\nD2026-03-01\nT-10.00\nPPayment three\n^\n")}});
        QCOMPARE(linkQuestions().size(),3);
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));QTRY_COMPARE(window->property("currentPage").toString(),"review");
        const auto crowded=linkQuestions().first().toMap();
        QVERIFY(QMetaObject::invokeMethod(window,"selectReviewLink",Q_ARG(QVariant,crowded.value("key")),Q_ARG(QVariant,QVariant(1))));
        QCOMPARE(choices().size(),1);
        // Rejecting a third contender must not check the remaining mirror.
        const auto third=linkQuestions().last().toMap();
        QVERIFY(QMetaObject::invokeMethod(window,"stageTransferDecision",Q_ARG(QVariant,QVariant(third)),Q_ARG(QVariant,QVariant("not_linked"))));
        QCOMPARE(choices().size(),3);
        QCOMPARE(choices().value(third.value("key").toString()).toMap().value("action").toString(),QString("not_linked"));
        QVERIFY(QMetaObject::invokeMethod(window,"reconcileReviewDecisions"));
        QCOMPARE(choices().size(),3);
        const auto middle=linkQuestions()[1].toMap();
        QCOMPARE(choices().value(middle.value("key").toString()).toMap().value("action").toString(),QString("undecided"));
    }
    void reviewPendingDecisions() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        const auto choices=[&]{return window->property("reviewLinkChoices").value<QJSValue>().toVariant().toMap();};
        const auto questions=[&]{return m.state().value("reviewQuestions").toList();};
        const auto choose=[&](const QVariantMap& q,int index){return QMetaObject::invokeMethod(window,"selectReviewLink",Q_ARG(QVariant,q.value("key")),Q_ARG(QVariant,QVariant(index)));};
        const auto stage=[&](const QVariantMap& q,const QString& action){return QMetaObject::invokeMethod(window,"stageTransferDecision",Q_ARG(QVariant,QVariant(q)),Q_ARG(QVariant,QVariant(action)));};
        create(m,dir.path()+"/doc");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"create_account",{{"id","2"},{"name","Savings"},{"currency","CAD"},{"date","2026-01-01"}});run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-02-01\nT10.00\nPA\n^\nD2026-02-01\nT10.00\nPB\n^\nD2026-02-01\nT20.00\nPC\n^\nD2026-02-01\nT30.00\nPD\n^\n")}});
        run(m,"select_account",{{"id","1"}});
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-02-01\nT-10.00\nPE\n^\nD2026-02-01\nT-10.00\nPF\n^\nD2026-02-01\nT-20.00\nPG\n^\nD2026-02-01\nT-30.00\nPH\n^\n")}});
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));QTRY_COMPARE(window->property("currentPage").toString(),QString("review"));
        QTRY_COMPARE(choices().size(),2);
        if(qEnvironmentVariableIsSet("ISPENTIT_PENDING_CAPTURE")){QTest::qWait(150);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_PENDING_CAPTURE")));}
        auto ordered=window->property("orderedReviewRows").value<QJSValue>().toVariant().toList();QCOMPARE(ordered.size(),4);
        const auto single=ordered[0].toMap(), other=ordered[1].toMap(), multi=ordered[2].toMap();
        QCOMPARE(single.value("rows").toList().size(),2);QCOMPARE(other.value("rows").toList().size(),2);QCOMPARE(multi.value("rows").toList().size(),3);
        QVERIFY(choose(single,1));QCOMPARE(choices().value(single.value("key").toString()).toMap().value("action").toString(),QString("not_linked"));
        ordered=window->property("orderedReviewRows").value<QJSValue>().toVariant().toList();QCOMPARE(ordered[0].toMap().value("key"),single.value("key"));
        QVERIFY(stage(single,"undecided"));QVERIFY(choose(multi,1));
        const auto mirror=ordered[3].toMap();
        const auto multiKey=multi.value("key").toString(), mirrorKey=mirror.value("key").toString();
        const auto independent=choices().value(other.value("key").toString());
        const auto deferred=choices().value(single.value("key").toString());
        const auto orderKeys=[&]{QStringList keys;for(const auto& value:window->property("orderedReviewRows").value<QJSValue>().toVariant().toList())keys.push_back(value.toMap().value("key").toString());return keys;};
        const auto initialOrder=orderKeys();
        QStringList beforeSelection;for(const auto& value:ordered)beforeSelection.push_back(value.toMap().value("key").toString());
        QCOMPARE(initialOrder,beforeSelection);
        const auto generationBeforeSwitch=m.state().value("reviewGeneration");
        QCOMPARE(choices().value(mirrorKey).toMap().value("index").toInt(),2);
        const auto candidate=[&](const QString& key,int index) -> QQuickItem* {
            const auto find=[&](auto&& self,QQuickItem* item) -> QQuickItem* {
                const auto value=item->property("modelData");
                const auto data=value.metaType()==QMetaType::fromType<QJSValue>()?value.value<QJSValue>().toVariant().toMap():value.toMap();
                if(item->property("counterpart").isValid() && data.value("key").toString()==key)
                    return visualItem(item,QString("reviewLinkCandidate_%1").arg(index));
                for(auto* child:item->childItems())if(auto* found=self(self,child))return found;
                return nullptr;
            };
            return find(find,window->contentItem());
        };
        window->resize(1500,1400);
        QTRY_VERIFY(candidate(mirrorKey,1));
        QVERIFY(!candidate(mirrorKey,1)->isEnabled());
        QVERIFY(candidate(mirrorKey,1)->opacity()<0.5);
        QVERIFY(candidate(mirrorKey,2)->isEnabled()); // Checked partner can still be unchecked.
        QVERIFY(candidate(multiKey,2)->isEnabled()); // An inferred mirror does not block a switch.
        QCOMPARE(candidate(multiKey,2)->opacity(),1.0);
        if(qEnvironmentVariableIsSet("ISPENTIT_DISABLED_CAPTURE")){QTest::qWait(150);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_DISABLED_CAPTURE")));}
        QVERIFY(choose(multi,2)); // Directly replace the partner claimed by the inferred mirror.
        QCOMPARE(choices().value(multiKey).toMap().value("index").toInt(),2);
        QCOMPARE(choices().value(mirrorKey).toMap().value("index").toInt(),1);
        QVERIFY(candidate(mirrorKey,1)->isEnabled());
        QVERIFY(!candidate(mirrorKey,2)->isEnabled());
        QCOMPARE(orderKeys(),initialOrder);
        QVERIFY(choose(multi,2)); // Uncheck, then choose the other partner.
        QCOMPARE(choices().value(multiKey).toMap().value("action").toString(),QString("not_linked"));
        QCOMPARE(choices().value(mirrorKey).toMap().value("action").toString(),QString("undecided"));
        QVERIFY(candidate(mirrorKey,1)->isEnabled());
        QVERIFY(candidate(mirrorKey,2)->isEnabled());
        QCOMPARE(candidate(mirrorKey,2)->opacity(),1.0);
        QVERIFY(QMetaObject::invokeMethod(window,"reconcileReviewDecisions"));
        QCOMPARE(choices().value(mirrorKey).toMap().value("action").toString(),QString("undecided"));
        QVERIFY(choose(multi,1));
        QCOMPARE(choices().value(multiKey).toMap().value("index").toInt(),1);
        QCOMPARE(choices().value(mirrorKey).toMap().value("index").toInt(),2);
        QCOMPARE(choices().value(other.value("key").toString()),independent);
        QCOMPARE(choices().value(single.value("key").toString()),deferred);
        QCOMPARE(orderKeys(),initialOrder);
        // An explicit rejection of the mirror must survive subsequent changes.
        QVERIFY(stage(mirror,"not_linked"));QVERIFY(choose(multi,2));
        QCOMPARE(choices().value(mirrorKey).toMap().value("action").toString(),QString("not_linked"));
        QVERIFY(stage(mirror,"undecided"));QVERIFY(choose(multi,1));
        QCOMPARE(choices().value(mirrorKey).toMap().value("action").toString(),QString("undecided"));
        // Explicitly choose this partner for the later preservation checks.
        QVERIFY(choose(mirror,2));
        QCOMPARE(m.state().value("reviewGeneration"),generationBeforeSwitch);
        const auto selected=choices().value(multi.value("key").toString()).toMap();QCOMPARE(selected.value("action").toString(),QString("link"));
        QVariantMap remaining;
        for(const auto& value:questions()){const auto q=value.toMap();if(q.value("key")!=multi.value("key") && q.value("rows").toList().size()>2)remaining=q;}
        QVERIFY(!remaining.isEmpty());QVERIFY(choose(remaining,choices().value(remaining.value("key").toString()).toMap().value("index").toInt()));
        const auto rejection=choices().value(remaining.value("key").toString()).toMap();
        QCOMPARE(rejection.value("action").toString(),QString("not_linked"));
        // Immediate rejection retains unrelated staged links and rejections.
        QVERIFY(QMetaObject::invokeMethod(window,"answerReview",Q_ARG(QVariant,QVariant(single)),Q_ARG(QVariant,QVariant("not_linked")),Q_ARG(QVariant,QVariant(QVariantList{}))));
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QTRY_VERIFY(!choices().contains(single.value("key").toString()));
        QCOMPARE(choices().value(multi.value("key").toString()).toMap(),selected);
        QCOMPARE(choices().value(remaining.value("key").toString()).toMap(),rejection);
        run(m,"automatic_review_settings",{{"kind","link"},{"enabled",true}});
        // Immediate Link is explicitly one pair even with Auto Link enabled.
        const auto rows=other.value("rows").toList();const auto partner=rows[1].toMap();
        run(m,"review_link_preview",{{"question",other.value("key")},{"generation",m.state().value("reviewGeneration")},{"answer","link"},{"onlyThisPair",true},{"selected",rows},{"leftAllocation",partner.value("suggestedLeftAllocation")},{"rightAllocation",partner.value("suggestedRightAllocation")}});
        QTRY_VERIFY(!choices().contains(other.value("key").toString()));QCOMPARE(choices().value(multi.value("key").toString()).toMap(),selected);
        QCOMPARE(choices().value(remaining.value("key").toString()).toMap(),rejection);
        const auto beforeFailure=choices();
        QVariantList invalid{QVariantMap{{"question",multi.value("key")},{"generation","-1"},{"answer","not_linked"}}};
        run(m,"review_batch",{{"groups",invalid}},false);
        QCOMPARE(choices(),beforeFailure);
        QVERIFY(QMetaObject::invokeMethod(window,"reconcileReviewDecisions"));
        QCOMPARE(choices().value(remaining.value("key").toString()).toMap().value("action").toString(),QString("not_linked"));
        QVERIFY(QMetaObject::invokeMethod(window,"applyReviewDecisions"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));QTRY_COMPARE(questions().size(),0);
    }
    void reviewReciprocalTransferChoices() {
        QTemporaryDir dir;
        ImportModel model(storage::document_gateway());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("workflow",&model);
        engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
        QVERIFY(window);

        create(model,dir.path()+"/review");
        const auto importAccount=[&](const QByteArray& name,const QByteArray& other,bool outgoing) {
            QByteArray data="!Account\nN"+name+"\nTBank\n^\n!Type:Bank\n";
            const QByteArray sign=outgoing?"-":"";
            const QByteArray destination="L["+other+"]\n";
            for(const auto* date:{"2026-01-22","2026-02-01","2026-02-03","2026-02-05"}){
                for(int occurrence=0;occurrence<2;++occurrence)
                    data+="D"+QByteArray(date)+"\nT"+sign+"10\nPTransfer\n"+destination+"^\n";
            }
            data+="D2026-03-01\nT"+sign+"20\nPFirst\n"+destination+"^\n";
            data+="D2026-03-01\nT"+sign+"20\nPSecond\n"+(outgoing?QByteArray{}:destination)+"^\n";
            run(model,"import",{{"path",fixture(dir.path(),data)}});
            run(model,"map_import",{{"mappings",QVariantList{QVariantMap{
                {"source",0},{"create",true},{"useReportedOpening",false},{"currency","CAD"},{"date","2026-01-01"}}}}});
        };
        importAccount("Checking","Savings",true);
        importAccount("Savings","Checking",false);
        QCOMPARE(model.state().value("balance").toString(),QString("220.00"));
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));
        QTRY_COMPARE(window->property("currentPage").toString(),QString("review"));

        const auto reviewQuestions=[&]{return model.state().value("reviewQuestions").toList();};
        QTRY_COMPARE(reviewQuestions().size(),11);
        QList<QVariantMap> repeated,nearby,partlyReciprocal;
        for(const auto& value:reviewQuestions()){
            const auto question=value.toMap();
            QCOMPARE(question.value("kind").toString(),QString("link"));
            const auto rows=question.value("rows").toList();
            const auto first=rows.front().toMap();
            const auto date=first.value("date").toString();
            if(date=="2026-01-22"){
                QCOMPARE(first.value("accountName").toString(),QString("Checking"));
                QCOMPARE(rows.size(),3);
                repeated.push_back(question);
            }else if(date.startsWith("2026-02-")){
                QCOMPARE(first.value("accountName").toString(),QString("Checking"));
                QCOMPARE(rows.size(),7);
                nearby.push_back(question);
            }else{
                // The uncategorized withdrawal is only offered from the deposits.
                // Keep both of those choices while suppressing their reciprocal ones.
                if(first.value("accountName")=="Savings"){
                    QCOMPARE(rows.size(),2);
                    QCOMPARE(rows[1].toMap().value("payee").toString(),QString("Second"));
                }else{
                    QCOMPARE(rows.size(),3);
                }
                partlyReciprocal.push_back(question);
            }
        }
        QCOMPARE(repeated.size(),2);
        QCOMPARE(nearby.size(),6);
        QCOMPARE(partlyReciprocal.size(),3);

        QVERIFY(QMetaObject::invokeMethod(window,"selectReviewLink",
            Q_ARG(QVariant,repeated.front().value("key")),Q_ARG(QVariant,QVariant(1))));
        const auto pending=window->property("reviewLinkChoices").value<QJSValue>().toVariant().toMap();
        QCOMPARE(pending.size(),2);
        const auto inferred=pending.value(repeated.back().value("key").toString()).toMap();
        QCOMPARE(inferred.value("action").toString(),QString("link"));
        QCOMPARE(inferred.value("index").toInt(),2);
        QVERIFY(inferred.value("auto").toBool());

        QVERIFY(QMetaObject::invokeMethod(window,"applyReviewDecisions"));
        QTRY_VERIFY_WITH_TIMEOUT(!model.busy(),30000);
        QVERIFY2(model.error().isEmpty(),qPrintable(model.error()));
        QTRY_COMPARE(reviewQuestions().size(),9);
        for(const auto& value:reviewQuestions())
            QVERIFY(value.toMap().value("rows").toList().front().toMap().value("date")!="2026-01-22");
        QCOMPARE(model.state().value("balance").toString(),QString("200.00"));
        run(model,"undo_action",model.state().value("actionUndo").toMap());
        QCOMPARE(reviewQuestions().size(),11);
        QCOMPARE(model.state().value("balance").toString(),QString("220.00"));
        run(model,"redo_action",model.state().value("actionRedo").toMap());
        QCOMPARE(reviewQuestions().size(),9);
        QCOMPARE(model.state().value("balance").toString(),QString("200.00"));
    }
    void ledgerSamePayment() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        const auto path=dir.path()+"/doc";
        run(m,"create",{{"path",path},{"protected",false},{"name","Checking"},{"currency","CAD"},{"defaultCategories",true}});run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"create_account",{{"id","2"},{"name","Visa"},{"currency","CAD"},{"date","2026-01-01"}});run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});run(m,"select_account",{{"id","1"}});
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-01-15\nT-450.00\nPVisa payment\nL[Visa]\n^\n")}});
        run(m,"select_account",{{"id","2"}});
        const auto visaBefore=m.rowCount();QVERIFY(m.state().value("transferDoubles").toMap().isEmpty());QVERIFY(m.state().value("linkedRows").toMap().isEmpty());
        run(m,"import",{{"path",fixture(dir.path(),"!Type:CCard\nD2026-01-15\nT450.00\nPPayment from Checking\nL[Checking]\n^\n")}});
        QCOMPARE(m.rowCount(),visaBefore+1);QCOMPARE(m.state().value("balance").toString(),QString("900.00"));
        const auto marksFor=[&](const QString& account){int count=0;const auto rows=m.state().value("transferDoubles").toMap();for(auto it=rows.cbegin();it!=rows.cend();++it)if(it.value().toMap().value("account").toString()==account)++count;return count;};
        QCOMPARE(marksFor("2"),2);QVERIFY(m.state().value("linkedRows").toMap().isEmpty());
        window->setProperty("editorClosed",true);
        QList<int> marked;
        for(int i=0;i<m.rowCount();++i){const auto record=m.rowRecord(i);const auto key=record.value("batch").toString()+":"+QString::number(record.value("ordinal").toInt());if(m.state().value("transferDoubles").toMap().contains(key))marked.push_back(i);}
        QCOMPARE(marked.size(),2);
        run(m,"select",{{"row",marked.front()}});
        QTRY_VERIFY(visualItem(window->contentItem(),"ledgerSamePaymentNo"));
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"ledgerSamePaymentNo"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.rowCount(),visaBefore+1);QVERIFY(m.state().value("transferDoubles").toMap().isEmpty());
        auto* ledger=visualItem(window->contentItem(),"durableLedger");QVERIFY(ledger);ledger->forceActiveFocus();QTest::keySequence(window,QKeySequence::Undo);
        QVERIFY(QMetaObject::invokeMethod(window->findChild<QObject*>("confirmActionUndo"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(marksFor("2"),2);
        run(m,"select",{{"row",marked.front()}});run(m,"select",{{"row",marked.back()},{"toggle",true}});
        QCOMPARE(m.state().value("selectionCount").toInt(),2);
        auto* link=window->findChild<QObject*>("mergeSelection");QVERIFY(link);QCOMPARE(link->property("text").toString(),QString("Link to other account…"));QVERIFY(!link->property("enabled").toBool());
        QVERIFY(QMetaObject::invokeMethod(window,"ledgerMerge"));
        auto* dialog=window->findChild<QObject*>("ledgerTransferMerge");QVERIFY(dialog);QTRY_VERIFY(dialog->property("visible").toBool());
        QVERIFY(!window->findChild<QObject*>("reviewSurvivor")->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(window->findChild<QObject*>("cancelLedgerTransferMerge"),"clicked"));
        QTRY_VERIFY(!dialog->property("visible").toBool());QCOMPARE(m.rowCount(),visaBefore+1);QCOMPARE(m.state().value("balance").toString(),QString("900.00"));
        QVERIFY(QMetaObject::invokeMethod(window,"ledgerMerge"));QTRY_VERIFY(dialog->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(window->findChild<QObject*>("confirmLedgerTransferMerge"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.rowCount(),visaBefore);QCOMPARE(m.state().value("balance").toString(),QString("450.00"));QVERIFY(m.state().value("transferDoubles").toMap().isEmpty());
        const auto linkText=[&]{QStringList labels;const auto linked=m.state().value("linkedRows").toMap();for(auto it=linked.cbegin();it!=linked.cend();++it)labels<<it.value().toString();return labels;};
        QCOMPARE(linkText().size(),2);QVERIFY(linkText().join(" ").contains("Checking"));QVERIFY(linkText().join(" ").contains("Visa"));
        run(m,"select_account",{{"id","1"}});QCOMPARE(m.state().value("balance").toString(),QString("-450.00"));
        ledger=visualItem(window->contentItem(),"durableLedger");ledger->forceActiveFocus();QTest::keySequence(window,QKeySequence::Undo);
        QVERIFY(QMetaObject::invokeMethod(window->findChild<QObject*>("confirmActionUndo"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("balance").toString(),QString("-900.00"));QVERIFY(m.state().value("linkedRows").toMap().isEmpty());QCOMPARE(marksFor("1"),2);
        run(m,"select_account",{{"id","2"}});QCOMPARE(m.rowCount(),visaBefore+1);QCOMPARE(m.state().value("balance").toString(),QString("900.00"));
        marked.clear();for(int i=0;i<m.rowCount();++i){const auto record=m.rowRecord(i);const auto key=record.value("batch").toString()+":"+QString::number(record.value("ordinal").toInt());if(m.state().value("transferDoubles").toMap().contains(key))marked.push_back(i);}
        QCOMPARE(marked.size(),2);
        run(m,"select",{{"row",marked.front()}});run(m,"select",{{"row",marked.back()},{"toggle",true}});
        QVERIFY(QMetaObject::invokeMethod(window,"ledgerMerge"));QTRY_VERIFY(dialog->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(window->findChild<QObject*>("confirmLedgerTransferMerge"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.rowCount(),visaBefore);QCOMPARE(m.state().value("balance").toString(),QString("450.00"));
        run(m,"close");run(m,"open",{{"path",path}});run(m,"select_account",{{"id","2"}});
        QCOMPARE(m.rowCount(),visaBefore);QVERIFY(linkText().join(" ").contains("Checking"));
        run(m,"commit");QVERIFY(m.state().value("linkedRows").toMap().isEmpty());QCOMPARE(m.state().value("balance").toString(),QString("450.00"));
        run(m,"select_account",{{"id","1"}});QVERIFY(m.state().value("linkedRows").toMap().isEmpty());QCOMPARE(m.state().value("balance").toString(),QString("-450.00"));
    }
    void ledgerMergeAfterTransferRejection() {
        QTemporaryDir dir;
        ImportModel model(storage::document_gateway());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("workflow",&model);
        engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
        QVERIFY(window);
        const auto path=dir.path()+"/doc";
        run(model,"create",{{"path",path},{"protected",false},{"name","Checking"},{"currency","CAD"}});
        run(model,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(model,"create_account",{{"id","2"},{"name","Savings"},{"currency","CAD"},{"date","2026-01-01"}});
        run(model,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(model,"automatic_review_settings",{{"kind","link"},{"enabled",false}});
        const auto import=[&](bool outgoing){
            QByteArray data;
            for(int i=1;i<=3;++i){
                data+=i==3?"D2026-03-01\n":"D2026-02-01\n";
                data+=outgoing?"T-10\nPOutgoing ":"T10\nPIncoming ";
                data+=QByteArray::number(i);
                data+=outgoing?"\nL[Savings]\n^\n":"\nL[Checking]\n^\n";
            }
            run(model,"import",{{"path",fixture(dir.path(),data)}});
        };
        run(model,"select_account",{{"id","1"}});
        import(true);
        run(model,"select_account",{{"id","2"}});
        import(false);
        const auto card=[&](const QString& payee){
            for(const auto& value:model.state().value("reviewQuestions").toList()){
                const auto question=value.toMap();
                const auto rows=question.value("rows").toList();
                if(rows.size()>1 && rows.front().toMap().value("payee")==payee)return question;
            }
            return QVariantMap{};
        };
        for(const auto* payee:{"Outgoing 1","Outgoing 3"}){
            const auto question=card(payee);
            QVERIFY(!question.isEmpty());
            run(model,"review_answer",{{"answer","not_linked"},{"question",question.value("key")},
                                       {"generation",model.state().value("reviewGeneration")}});
        }
        const auto second=card("Outgoing 2");
        const auto rows=second.value("rows").toList();
        QCOMPARE(rows.size(),3);
        QVariantMap secondBank;
        for(const auto& row:rows)if(row.toMap().value("payee")=="Incoming 2")secondBank=row.toMap();
        QVERIFY(!secondBank.isEmpty());
        run(model,"review_answer",{{"answer","link"},{"question",second.value("key")},{"onlyThisPair",true},
                                   {"generation",model.state().value("reviewGeneration")},
                                   {"selected",QVariantList{rows.front(),secondBank}}});
        run(model,"automatic_review_settings",{{"kind","link"},{"enabled",true}});
        const auto prior=model.state().value("actionUndo").toMap().value("id");
        QVERIFY(!prior.toString().isEmpty());
        QVERIFY(card("Outgoing 1").isEmpty() && card("Outgoing 3").isEmpty());
        QCOMPARE(model.state().value("balance").toString(),"50.00");
        const auto selectRows=[&](const QString& incoming,const QString& extra){
            int bank=-1,generated=-1;
            for(int i=0;i<model.rowCount();++i){
                const auto record=model.rowRecord(i);
                const bool created=record.value("batch").toString().startsWith("~transfer-");
                if(!created && record.value("payee")==incoming)bank=i;
                if(created && record.value("payee")==extra)generated=i;
            }
            QVERIFY(bank>=0 && generated>=0);
            run(model,"select",{{"row",bank}});
            run(model,"select",{{"row",generated},{"toggle",true}});
        };
        selectRows("Incoming 3","Outgoing 1");
        run(model,"review_rejected_merge_preview",{},false);
        QCOMPARE(model.state().value("actionUndo").toMap().value("id"),prior);
        selectRows("Incoming 1","Outgoing 1");
        auto* dialog=window->findChild<QObject*>("ledgerTransferMerge");
        QVERIFY(dialog);
        auto* merge=window->findChild<QObject*>("duplicateMergeSelection");
        QVERIFY(merge && merge->property("enabled").toBool());
        QVERIFY(QMetaObject::invokeMethod(merge,"triggered"));
        QTRY_VERIFY(dialog->property("visible").toBool());
        const auto preview=model.state().value("reviewLinkPreview").toMap();
        QVERIFY(preview.value("rejectedMerge").toBool());
        QCOMPARE(preview.value("postings").toList().size(),2);
        QVERIFY(QMetaObject::invokeMethod(window->findChild<QObject*>("cancelLedgerTransferMerge"),"clicked"));
        QVERIFY(!dialog->property("visible").toBool());
        QCOMPARE(model.state().value("actionUndo").toMap().value("id"),prior);
        QVERIFY(QMetaObject::invokeMethod(merge,"triggered"));
        QTRY_VERIFY(dialog->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(window->findChild<QObject*>("confirmLedgerTransferMerge"),"clicked"));
        QTRY_VERIFY_WITH_TIMEOUT(!model.busy(),30000);
        QVERIFY2(model.error().isEmpty(),qPrintable(model.error()));
        QCOMPARE(model.state().value("actionUndo").toMap().value("label").toString(),"Merge");
        QCOMPARE(model.state().value("balance").toString(),"40.00");
        QCOMPARE(model.state().value("linkedRows").toMap().size(),4);
        QVERIFY(card("Outgoing 3").isEmpty());
        run(model,"select_account",{{"id","1"}});
        QCOMPARE(model.state().value("balance").toString(),"-40.00");
        run(model,"undo_action",model.state().value("actionUndo").toMap());
        QCOMPARE(model.state().value("actionUndo").toMap().value("id"),prior);
        QCOMPARE(model.state().value("balance").toString(),"-50.00");
        QVERIFY(card("Outgoing 1").isEmpty() && card("Outgoing 3").isEmpty());
        QCOMPARE(model.state().value("linkedRows").toMap().size(),2);
        run(model,"redo_action",model.state().value("actionRedo").toMap());
        QCOMPARE(model.state().value("balance").toString(),"-40.00");
        run(model,"close");
        run(model,"open",{{"path",path}});
        QCOMPARE(model.state().value("balance").toString(),"-40.00");
        QCOMPARE(model.state().value("linkedRows").toMap().size(),4);
        QVERIFY(card("Outgoing 3").isEmpty());
    }
    void unifiedReviewLinkDifference() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        run(m,"create",{{"path",dir.path()+"/doc"},{"protected",false},{"name","Checking"},{"currency","CAD"},{"defaultCategories",true}});run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT-10.40\nPTransfer\nL[Wise]\n^\n")}});
        run(m,"create_account",{{"id","2"},{"name","Wise"},{"currency","CAD"},{"date","2026-01-01"}});run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT10.00\nPTransfer\n^\n")}});
        QCOMPARE(m.state().value("reviewCount").toInt(),1);QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));
        QTRY_VERIFY(visualItem(window->contentItem(),"reviewLinkCandidate_1"));
        QVERIFY(!visualItem(window->contentItem(),"reviewLinkCandidate_1")->property("checked").toBool());
        QVERIFY(!visualItem(window->contentItem(),"reviewYes")->isEnabled());
        auto* warning=visualItem(window->contentItem(),"reviewAmountDifference_1");QVERIFY(warning);QVERIFY(warning->isVisible());
        QCOMPARE(warning->property("text").toString(),QString("Amounts differ — review before linking"));
        QVariant groups;QVERIFY(QMetaObject::invokeMethod(window,"linkSelectedGroups",Q_RETURN_ARG(QVariant,groups)));QVERIFY(groups.toList().isEmpty());
        if(qEnvironmentVariableIsSet("ISPENTIT_DIFFERENCE_CHOICE_CAPTURE")){QTest::qWait(150);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_DIFFERENCE_CHOICE_CAPTURE")));}
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewLinkCandidate_1"),"clicked"));
        QTRY_VERIFY(visualItem(window->contentItem(),"reviewLinkCandidate_1")->property("checked").toBool());QTRY_VERIFY(visualItem(window->contentItem(),"reviewYes")->isEnabled());
        QTRY_VERIFY(visualItem(window->contentItem(),"reviewNo"));QCOMPARE(visualItem(window->contentItem(),"reviewNo")->property("text").toString(),QString("Not this transfer"));
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewYes"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        auto* popup=window->findChild<QObject*>("reviewDifference");QVERIFY(popup);QTRY_VERIFY(popup->property("visible").toBool());QCOMPARE(m.state().value("reviewLinkPreview").toMap().value("common").toString(),"10.00");QCOMPARE(m.state().value("reviewLinkPreview").toMap().value("remainder").toString(),"0.40");
        if(qEnvironmentVariableIsSet("ISPENTIT_REVIEW_CAPTURE")){QTest::qWait(150);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_REVIEW_CAPTURE")));}
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewDifferenceNo"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY(!popup->property("visible").toBool());QCOMPARE(m.state().value("reviewCount").toInt(),1);
        QTRY_VERIFY(visualItem(window->contentItem(),"reviewLinkCandidate_1"));QTRY_VERIFY(visualItem(window->contentItem(),"reviewLinkCandidate_1")->property("checked").toBool());QTRY_VERIFY(visualItem(window->contentItem(),"reviewYes")->isEnabled());QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewYes"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QTRY_VERIFY(popup->property("visible").toBool());
        auto* category=visualItem(window->contentItem(),"reviewRemainderCategory");QVERIFY(category);QVERIFY(category->property("count").toInt()>1);category->setProperty("currentIndex",1);
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewDifferenceYes"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));QCOMPARE(m.state().value("reviewCount").toInt(),0);QCOMPARE(m.state().value("balance").toString(),"10.00");
        visualItem(window->contentItem(),"reviewQuestions")->forceActiveFocus();QTest::keySequence(window,QKeySequence::Undo);QVERIFY(QMetaObject::invokeMethod(window->findChild<QObject*>("confirmActionUndo"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));QCOMPARE(m.state().value("reviewCount").toInt(),1);
    }
    void undoSelectedImport() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        create(m,dir.path()+"/doc");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT1\nPFirst\n^\n")}});
        run(m,"create_account",{{"id","2"},{"name","Savings"},{"currency","CAD"},{"date","2026-01-01"}});
        run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-02\nT2\nPWrong account\n^\n")}});
        QCOMPARE(m.state().value("balance").toString(),"2.00");
        const auto savingsBatch=m.state().value("selected").toMap().value("batch");
        QVERIFY(!savingsBatch.toString().isEmpty());
        run(m,"inspect",{{"batch",savingsBatch},{"ordinal",0}});
        QCOMPARE(m.state().value("selectionCount").toInt(),1);
        run(m,"select_account",{{"id","1"}});
        QCOMPARE(m.state().value("undoableImports").toList().size(),2);
        QVERIFY(window->findChild<QObject*>("accountContextMenu"));
        QVERIFY(!window->findChild<QObject*>("undoLastImport"));
        auto* undo=window->findChild<QObject*>("editUndo");QVERIFY(undo);QVERIFY(undo->property("enabled").toBool());
        QVERIFY(QMetaObject::invokeMethod(undo,"triggered"));
        auto* actionConfirm=window->findChild<QObject*>("actionUndoConfirm");QVERIFY(actionConfirm);QTRY_VERIFY(actionConfirm->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(actionConfirm,"close"));
        QCOMPARE(m.state().value("undoableImports").toList().size(),2);
        QVERIFY(QMetaObject::invokeMethod(undo,"triggered"));
        QTRY_VERIFY(actionConfirm->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(window->findChild<QObject*>("confirmActionUndo"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("balance").toString(),"1.00");QCOMPARE(m.state().value("undoableImports").toList().size(),1);
        QVERIFY(QMetaObject::invokeMethod(window,"chooseAccount",Q_ARG(QVariant,QString("2"))));
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("accountId").toString(),"2");
        QCOMPARE(m.state().value("balance").toString(),"0.00");
        QVERIFY(m.state().value("selected").toMap().isEmpty());
        QCOMPARE(m.state().value("selectionCount").toInt(),0);
        QVERIFY(m.state().value("selectionFocusKey").toString().isEmpty());
        run(m,"select_account",{{"id","1"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-03\nT3\nPThird\n^\n")}});
        endUndoSession(m);
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
        QVERIFY(QMetaObject::invokeMethod(window->findChild<QObject*>("chooseImportUndo"),"clicked"));QTRY_VERIFY(window->findChild<QObject*>("importUndoPicker")->property("visible").toBool());
        QCOMPARE(window->findChild<QObject*>("importUndoList")->property("count").toInt(),2);
        QTRY_VERIFY(visualItem(window->contentItem(),"importUndoChoice_1"));
        auto* confirm=window->findChild<QObject*>("importUndoConfirm");QVERIFY(confirm);
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"importUndoChoice_1"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QTRY_VERIFY(confirm->property("visible").toBool());
        QCOMPARE(m.state().value("importUndoPreview").toMap().value("transactions").toInt(),1);
        if(qEnvironmentVariableIsSet("ISPENTIT_UNDO_CAPTURE")){QTest::qWait(150);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_UNDO_CAPTURE")));}
        QVERIFY(QMetaObject::invokeMethod(window->findChild<QObject*>("confirmImportUndo"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));QCOMPARE(m.state().value("balance").toString(),"3.00");
        run(m,"commit");QVERIFY(m.state().value("undoableImports").toList().isEmpty());
    }
    void importUndoOutcomes() {
        for(bool history:{false,true})for(int mode=0;mode<4;++mode){
            QTemporaryDir dir;auto gateway=std::make_unique<OutcomeGateway>();auto* fault=gateway.get();ImportModel m(std::move(gateway));create(m,dir.path()+"/doc");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
            run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT1\nPFirst\n^\n")}});
            const auto source=m.state().value("undoableImports").toList().first().toMap().value("source");
            if(!history && mode==0){
                run(m,"preview_import_undo",{{"source","missing-import"}},false);
                if(m.diagnosticsEnabled()){
                    const auto outcome=diagnostics::Collector::instance().snapshot().latest;
                    QCOMPARE(outcome.action,diagnostics::Action::preview_import_undo);
                    QCOMPARE(outcome.persistence,diagnostics::Persistence::not_applicable);
                }
            }
            run(m,"preview_import_undo",{{"source",source}});
            const auto preview=m.state().value("importUndoPreview").toMap();
            fault->groupFaultAction=history?"undo_action":"undo_import";fault->fault=mode==0?OutcomeGateway::before:mode==2?OutcomeGateway::unknown:OutcomeGateway::after;fault->failReviewRefresh=mode==3;
            const auto args=history?m.state().value("actionUndo").toMap():QVariantMap{{"source",source},{"token",preview.value("token")}};
            run(m,fault->groupFaultAction,args,mode==1);
            if(m.diagnosticsEnabled()){
                const auto outcome=diagnostics::Collector::instance().snapshot().latest;
                QCOMPARE(outcome.action,history?diagnostics::Action::undo_action:diagnostics::Action::undo_import);
                QCOMPARE(outcome.persistence,mode==0?diagnostics::Persistence::confirmed_unchanged:
                    mode==2?diagnostics::Persistence::unknown:diagnostics::Persistence::confirmed_saved);
            }
            if(mode==0){QVERIFY(m.state().value("active").toBool());QCOMPARE(m.state().value("balance").toString(),"1.00");}
            if(mode==1){QCOMPARE(m.state().value("balance").toString(),"0.00");QVERIFY(m.state().value("undoableImports").toList().isEmpty());}
            if(mode>=2)QVERIFY(!m.state().value("active").toBool());
            if(mode==3)QVERIFY(m.error().contains(history?"saved":"undone"));
        }
    }
    void reviewCleanup() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        const auto capture=[&](const QString& name){if(qEnvironmentVariableIsSet("ISPENTIT_REVIEW_CAPTURE_DIR")){QTest::qWait(150);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_REVIEW_CAPTURE_DIR")+"/"+name+".png"));}};
        create(m,dir.path()+"/doc");
        QVERIFY(root->setProperty("currentPage","review"));
        for(const auto& name:{"chooseImportUndo","commitImport","selectAllMerges","applyReviewDecisions","clearReviewSelection","resolveMappedTransfers"}) {
            auto* item=visualItem(window->contentItem(),name);QVERIFY(item);QVERIFY2(!item->property("visible").toBool(),name);
        }
        QVERIFY(!visualItem(window->contentItem(),"reviewUndo"));QVERIFY(!visualItem(window->contentItem(),"undoEdit"));QVERIFY(!visualItem(window->contentItem(),"ledgerReviewUndo"));
        capture("review-no-work");
        QVERIFY(!root->findChild<QObject*>("reviewIgnoreCommit"));QVERIFY(!root->findChild<QObject*>("reviewImportedCategories"));
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT1\nPFirst\n^\n")}});
        QVERIFY(root->setProperty("currentPage","review"));QCOMPARE(m.state().value("reviewCount").toInt(),0);
        if(qEnvironmentVariableIsSet("ISPENTIT_EMPTY_REVIEW_CAPTURE")){QTest::qWait(150);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_EMPTY_REVIEW_CAPTURE")));}
        capture("review-ready");
        window->resize(720,560);QTest::qWait(100);capture("review-narrow");
        auto* acceptButton=visualItem(window->contentItem(),"commitImport");QVERIFY(acceptButton->mapToScene(QPointF(acceptButton->width(),acceptButton->height())).x()<=window->width());
        window->resize(1440,850);
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"chooseImportUndo"),"clicked"));capture("undo-import-picker");QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("importUndoPicker"),"close"));
        QVERIFY(visualItem(window->contentItem(),"commitImport")->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"commitImport"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));QCOMPARE(m.state().value("newTransactions").toInt(),0);
        QVERIFY(!root->findChild<QObject*>("acceptanceDialog")->property("visible").toBool());
        QVERIFY(!visualItem(window->contentItem(),"openReviewTransfers"));
        QVERIFY(!root->findChild<QObject*>("transferDialog"));
        QVERIFY(!visualItem(window->contentItem(),"showAddTransfer"));
        QVERIFY(!visualItem(window->contentItem(),"createManualTransfer"));
        QVERIFY(root->setProperty("currentPage","settings"));
        auto* hidden=visualItem(window->contentItem(),"hiddenTransferSuggestions");
        QCOMPARE(hidden->property("text").toString(),QString("Hidden transfer matches…"));
        QVERIFY(QMetaObject::invokeMethod(hidden,"clicked"));
        auto* dialog=root->findChild<QObject*>("transferSuggestionSettings");QVERIFY(dialog);QTRY_VERIFY(dialog->property("visible").toBool());
        QCOMPARE(dialog->property("title").toString(),QString("Hidden transfer matches"));
        bool hideMatches=false;for(auto* child:dialog->findChildren<QObject*>())if(child->property("text").toString()=="Hide matches…")hideMatches=true;QVERIFY(hideMatches);
        capture("hidden-transfer-suggestions");QVERIFY(dialog->property("standardButtons").toInt()!=0);QVERIFY(QMetaObject::invokeMethod(dialog,"close"));
        run(m,"close");
    }
    void mappedTransferConfirmation() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);create(m,dir.path()+"/doc");
        run(m,"import",{{"path",fixture(dir.path(),"!Account\nNChecking\nTBank\n^\n!Type:Bank\nD2026-01-02\nT-10\nL[Unknown account]\n^\n")},{"profile","DMY"}});
        run(m,"map_import",{{"mappings",QVariantList{QVariantMap{{"source",0},{"create",true},{"useReportedOpening",false},{"currency","CAD"},{"date","2026-01-01"}}}}});
        QVERIFY(m.state().value("importGroup").toMap().value("unresolvedTransfers").toInt()>0);
        QVERIFY(root->setProperty("currentPage","review"));const auto balance=m.state().value("balance");const auto generation=m.state().value("reviewGeneration");
        auto* button=visualItem(window->contentItem(),"resolveMappedTransfers");QVERIFY(button);QTRY_VERIFY(button->isVisible());QVERIFY(QMetaObject::invokeMethod(button,"clicked"));
        auto* dialog=root->findChild<QObject*>("mappedTransferConfirm");QVERIFY(dialog);QTRY_VERIFY(dialog->property("visible").toBool());QVERIFY(!m.busy());QCOMPARE(m.state().value("reviewGeneration"),generation);
        if(qEnvironmentVariableIsSet("ISPENTIT_REVIEW_CAPTURE_DIR")){QTest::qWait(150);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_REVIEW_CAPTURE_DIR")+"/mapped-transfer-confirmation.png"));}
        QVERIFY(QMetaObject::invokeMethod(dialog,"reject"));QCOMPARE(m.state().value("balance"),balance);
        QVERIFY(QMetaObject::invokeMethod(button,"clicked"));QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"confirmMappedTransfers"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("balance"),balance);QVERIFY(m.state().value("importGroup").toMap().value("unresolvedTransfers").toInt()>0);run(m,"close");
    }
    void datasetAcceptanceAndRollback() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        const auto path=dir.path()+"/doc";create(m,path);run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT1\nPFirst\n^\nD2026-02-02\nTbad\nPFailure\n^\n")}});
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-03\nT2\nPSecond\n^\n")}});
        QCOMPARE(m.state().value("newTransactions").toInt(),2);QCOMPARE(m.state().value("importFailures").toInt(),1);
        run(m,"create_account",{{"id","2"},{"name","Other"},{"currency","USD"},{"date","2026-01-01"}});run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-04\nT3\nPThird\n^\n")}});
        auto* commit=visualItem(window->contentItem(),"commitImport");QVERIFY(commit && commit->property("enabled").toBool());QVERIFY(QMetaObject::invokeMethod(commit,"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QTRY_VERIFY(window->findChild<QObject*>("acceptanceDialog")->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"acceptAnyway"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("newTransactions").toInt(),0);QCOMPARE(m.state().value("importFailures").toInt(),1);QCOMPARE(m.state().value("balance").toString(),"3.00");
        run(m,"select_account",{{"id","1"}});QCOMPARE(m.state().value("balance").toString(),"3.00");
        endUndoSession(m);run(m,"discard",{{"token",m.state().value("rollback").toMap().value("token")}});QCOMPARE(m.state().value("balance").toString(),"3.00");QCOMPARE(m.state().value("importFailures").toInt(),0);
        run(m,"close");run(m,"open",{{"path",path}});QCOMPARE(m.state().value("newTransactions").toInt(),0);QCOMPARE(m.state().value("balance").toString(),"3.00");
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-05\nT4\nPNew\n^\n")}});QCOMPARE(m.state().value("newTransactions").toInt(),1);
        window->close();
        auto* quitDialog=window->findChild<QObject*>("quitCommitDialog");QVERIFY(quitDialog);
        QTRY_VERIFY(quitDialog->property("visible").toBool());
        checkDialogButtons(quitDialog,{"quitCommitYes","quitCommitNo","quitCommitCancel"});
        auto* cancel=visualItem(window->contentItem(),"quitCommitCancel");QVERIFY(cancel);QVERIFY(QMetaObject::invokeMethod(cancel,"clicked"));QVERIFY(m.state().value("active").toBool());
        window->close();QTRY_VERIFY(quitDialog->property("visible").toBool());
        auto* no=visualItem(window->contentItem(),"quitCommitNo");QVERIFY(no);
        no->forceActiveFocus();QTest::keyClick(window,Qt::Key_Space);
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy() && !m.state().value("active").toBool(),30000);
        ImportModel reopened(storage::document_gateway());run(reopened,"open",{{"path",path}});QCOMPARE(reopened.state().value("newTransactions").toInt(),1);QCOMPARE(reopened.state().value("balance").toString(),"7.00");
    }
    void cancelUpdateBeforeQuit() {
        QTemporaryDir dir;
        auto gateway=std::make_unique<OutcomeGateway>();
        auto* injected=gateway.get();
        ImportModel m(std::move(gateway));
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("workflow",&m);
        engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
        QVERIFY(window);
        const auto path=dir.path()+"/doc";
        create(m,path);
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT1\nPNew\n^\n")}});
        auto* prompt=window->findChild<QObject*>("quitCommitDialog");
        auto* failure=window->findChild<QObject*>("closeAuditFailure");
        QVERIFY(prompt && failure);

        // Start at the download completion signal without downloading or launching an installer.
        m.updates()->installPrepared();
        QTRY_VERIFY(prompt->property("opened").toBool());
        QVERIFY(window->property("installAfterQuit").toBool());
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"quitCommitCancel"),"clicked"));
        QTRY_VERIFY(!prompt->property("visible").toBool());
        QVERIFY(!window->property("installAfterQuit").toBool());
        QVERIFY(m.state().value("active").toBool());
        QCOMPARE(m.state().value("newTransactions").toInt(),1);

        // A retry keeps the update pending through the close check until the user returns.
        injected->failClose=true;
        m.updates()->installPrepared();
        QTRY_VERIFY(prompt->property("opened").toBool());
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"quitCommitNo"),"clicked"));
        QTRY_VERIFY(failure->property("opened").toBool());
        QVERIFY(window->property("installAfterQuit").toBool());
        QVERIFY(QMetaObject::invokeMethod(failure,"reject"));
        QTRY_VERIFY(!failure->property("visible").toBool());
        QVERIFY(!window->property("installAfterQuit").toBool());
        QVERIFY(m.state().value("active").toBool());

        // A previous attempt to proceed must not prevent dismissal on the next attempt.
        injected->failClose=false;
        m.updates()->installPrepared();
        QTRY_VERIFY(prompt->property("opened").toBool());
        QVERIFY(QMetaObject::invokeMethod(prompt,"reject"));
        QTRY_VERIFY(!prompt->property("visible").toBool());
        QVERIFY(!window->property("installAfterQuit").toBool());
        window->close();
        QTRY_VERIFY(prompt->property("opened").toBool());
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"quitCommitNo"),"clicked"));
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy() && !m.state().value("active").toBool(),30000);
        QTRY_VERIFY(!window->isVisible());
        QVERIFY(m.updates()->message().isEmpty());
        ImportModel reopened(storage::document_gateway());
        run(reopened,"open",{{"path",path}});
        QCOMPARE(reopened.state().value("newTransactions").toInt(),1);
        run(reopened,"close");
    }
    void warningAndQuitAcceptance() {
        QTemporaryDir dir;auto gateway=std::make_unique<OutcomeGateway>();auto* injected=gateway.get();ImportModel m(std::move(gateway));
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        create(m,dir.path()+"/doc");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nTbad\nPRepair\n^\n")}});
        auto edit=selected(m).value("draft").toMap();edit["total"]="1.00";auto splits=edit.value("splits").toList();auto split=splits[0].toMap();split["amount"]="1.00";splits[0]=split;edit["splits"]=splits;run(m,"save",edit);
        QVERIFY(m.state().value("canIgnoreWarnings").toBool());QVERIFY(!m.state().value("acceptanceWarnings").toList().isEmpty());
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"commitImport"),"clicked"));QTRY_VERIFY(window->findChild<QObject*>("acceptanceDialog")->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"acceptAnyway"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));QCOMPARE(m.state().value("newTransactions").toInt(),0);QCOMPARE(m.state().value("balance").toString(),"1.00");
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-02\nT2\nPNext\n^\n")}});injected->fault=OutcomeGateway::before;
        window->close();QTRY_VERIFY(window->findChild<QObject*>("quitCommitDialog")->property("visible").toBool());QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"quitCommitYes"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY(!m.error().isEmpty());QVERIFY(m.state().value("active").toBool());QCOMPARE(m.state().value("newTransactions").toInt(),1);QVERIFY(window->isVisible());
        injected->fault=OutcomeGateway::none;window->close();QTRY_VERIFY(window->findChild<QObject*>("quitCommitDialog")->property("visible").toBool());QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"quitCommitYes"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy() && !m.state().value("active").toBool(),30000);
        ImportModel reopened(storage::document_gateway());run(reopened,"open",{{"path",dir.path()+"/doc"}});QCOMPARE(reopened.state().value("newTransactions").toInt(),0);QCOMPARE(reopened.state().value("balance").toString(),"3.00");
    }
    void automaticImportDates() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        create(m,dir.path()+"/doc");
        auto* button=engine.rootObjects().first()->findChild<QObject*>("importStatement");
        QVERIFY(button);QVERIFY(button->property("enabled").toBool());
        const auto source=fixture(dir.path(),"D08/10/2026\nT1\n^\n");
        run(m,"import",{{"path",source}});
        QCOMPARE(m.state().value("importDateQuestion").toMap().value("example").toString(),QString("08/10/2026"));
        auto* dialog=engine.rootObjects().first()->findChild<QObject*>("importDateOrderDialog");
        QVERIFY(dialog);QVERIFY(dialog->property("visible").toBool());
        auto* confirm=engine.rootObjects().first()->findChild<QObject*>("confirmImportDate");
        QVERIFY(confirm);QVERIFY(!confirm->property("enabled").toBool());
        run(m,"cancel_import_date");
        QVERIFY(m.state().value("importDateQuestion").toMap().isEmpty());
        run(m,"import",{{"path",source}});
        fixture(dir.path(),"D12/31/2026\nT99\n^\n");
        run(m,"confirm_import_date",{{"profile","DMY"}});
        QVERIFY(m.state().value("importDateQuestion").toMap().isEmpty());
        QVERIFY(selected(m).value("source").toString().contains("08/10/2026"));
        QCOMPARE(selected(m).value("draft").toMap().value("date").toString(),QString("2026-10-08"));
        run(m,"close");create(m,dir.path()+"/other");
        run(m,"import",{{"path",source}});
        QVERIFY(m.state().value("importDateQuestion").toMap().isEmpty());
        QCOMPARE(selected(m).value("draft").toMap().value("date").toString(),QString("2026-12-31"));
        run(m,"close");create(m,dir.path()+"/iso");
        run(m,"import",{{"path",fixture(dir.path(),"D2026-10-08\nT1\n^\n")}});
        QVERIFY(m.state().value("importDateQuestion").toMap().isEmpty());
        QCOMPARE(selected(m).value("draft").toMap().value("date").toString(),QString("2026-10-08"));
        run(m,"close");create(m,dir.path()+"/ofx");
        const auto ofx=QFileInfo(QString::fromUtf8(ISPENTIT_REVIEW_FIXTURE)).absoluteDir().filePath("../statements/bank-sgml.ofx");
        run(m,"import",{{"path",ofx}});
        QVERIFY(m.state().value("importDateQuestion").toMap().isEmpty());
        QVERIFY(!m.state().value("importPlan").toList().isEmpty());
        run(m,"cancel_import_mapping");
        run(m,"close");create(m,dir.path()+"/conflict");
        run(m,"import",{{"path",fixture(dir.path(),"D20/10/2026\nT1\n^\nD10/20/2026\nT1\n^\n")}},false);
        QVERIFY(m.error().contains("conflicting date orders"));
    }
    void transferOutcomeRecovery() {
        for(const auto fault:{OutcomeGateway::before,OutcomeGateway::after,OutcomeGateway::unknown}) {
            QTemporaryDir dir;auto gateway=std::make_unique<OutcomeGateway>();auto* seam=gateway.get();ImportModel m(std::move(gateway));
            const auto path=dir.path()+"/doc";create(m,path);run(m,"create_account",{{"id","2"},{"name","Visa"},{"currency","CAD"},{"date","2026-01-01"}});run(m,"select_account",{{"id","1"}});seam->fault=fault;
            run(m,"transfer_manual",{{"link","lost-ack"},{"sequence",m.state().value("transferSequence")},{"operation","create-transfer"},{"destination","2"},{"date","2026-01-02"},{"amount","-100.00"}},fault==OutcomeGateway::after);
            if(fault==OutcomeGateway::unknown){QVERIFY(!m.state().value("active").toBool());QVERIFY(m.error().contains("could not be confirmed"));}else run(m,"close");
            seam->fault=OutcomeGateway::none;seam->attempted=false;run(m,"open",{{"path",path}});QCOMPARE(m.state().value("transfers").toList().size(),fault==OutcomeGateway::before?0:1);
        }
    }
    void qifTransferResolution() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        const auto path=dir.path()+"/doc";create(m,path);run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"create_account",{{"id","2"},{"name","Visa"},{"currency","CAD"},{"date","2026-01-01"}});
        run(m,"select_account",{{"id","1"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2/1/2026\nT-101\nSFee\n$-1\nS[Old Visa export]\n$-100\n^\n")},{"profile","DMY"}});
        QVERIFY(selected(m).value("diagnostic").toString().contains("Choose a destination for this transfer"));
        QCOMPARE(selected(m).value("draft").toMap().value("splits").toList().last().toMap().value("transferDestination").toString(),QString("Old Visa export"));
        QCOMPARE(m.state().value("reviewCount").toInt(),0);
        const auto warnings=m.state().value("acceptanceWarnings").toList();
        QCOMPARE(warnings.size(),1);
        QVERIFY(warnings.front().toMap().value("missingDestination").toBool());
        QCOMPARE(warnings.front().toMap().value("reason").toString(),QString("Synthetic test · 2026-01-02 · Old Visa export is not an account"));
        QVERIFY(!m.state().value("canIgnoreWarnings").toBool());
        auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));
        QTRY_VERIFY(window->property("currentPage").toString()=="review");
        auto* reviewButton=visualItem(window->contentItem(),"reviewNavigation");
        QCOMPARE(reviewButton->property("text").toString(),QString("Review (0) [1]"));
        QAccessible::setActive(true);
        auto* reviewAccessible=QAccessible::queryAccessibleInterface(reviewButton);QVERIFY(reviewAccessible);
        QCOMPARE(reviewAccessible->text(QAccessible::Name),QString("Review, 0 questions, 1 warning"));
        QCOMPARE(visualItem(window->contentItem(),"reviewSheet")->property("title").toString(),QString("Review (0) [1]"));
        auto* warningCount=visualItem(window->contentItem(),"missingDestinationWarnings");
        QVERIFY(warningCount && warningCount->isVisible());
        QCOMPARE(warningCount->property("text").toString(),QString("Warnings [1]"));
        QVERIFY(!visualItem(window->contentItem(),"reviewIssue_inspect"));
        auto* warningLine=visualItem(window->contentItem(),"missingDestinationLine_0");
        QVERIFY(warningLine);
        QCOMPARE(warningLine->property("text").toString(),QString("Synthetic test · 2026-01-02 · Old Visa export is not an account"));
        QVERIFY(QMetaObject::invokeMethod(warningLine,"clicked"));
        QTRY_VERIFY(!m.busy() && window->property("currentPage").toString()=="ledger");
        run(m,"commit",{},false);QVERIFY(m.error().contains("is not an account"));QVERIFY(m.error().contains("Old Visa export"));
        QVERIFY(QMetaObject::invokeMethod(window,"requestCommit"));QTRY_VERIFY(root->findChild<QObject*>("acceptanceDialog")->property("visible").toBool());
        QVERIFY(!visualItem(window->contentItem(),"acceptAnyway")->property("visible").toBool());
        auto* dialogLine=visualItem(window->contentItem(),"acceptanceWarning_0");
        QVERIFY(dialogLine);
        QCOMPARE(dialogLine->property("text").toString(),QString("Synthetic test · 2026-01-02 · Old Visa export is not an account — Must be fixed before accepting"));
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("acceptanceDialog"),"reject"));
        const auto visual=[](auto&& self,QQuickItem* item)->QQuickItem*{if(item->objectName()=="splitCategory_1")return item;for(auto* child:item->childItems())if(auto* found=self(self,child))return found;return nullptr;};
        QTRY_VERIFY(visual(visual,window->contentItem()));
        auto* category=visual(visual,window->contentItem());category->forceActiveFocus();
        category->setProperty("text","Visa");QVERIFY(QMetaObject::invokeMethod(category,"textEdited"));
        QTest::keyClick(window,Qt::Key_Return);QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
        QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("transfers").toList().size(),1);
        const auto source=selected(m);
        const auto sourceBatch=source.value("batch").toString();
        const auto savedSplits=source.value("draft").toMap().value("splits").toList();
        QCOMPARE(savedSplits.last().toMap().value("categoryDisplay").toString(),QString("Visa [Account]"));
        QVERIFY(savedSplits.last().toMap().value("transferAmount").toBool());
        const auto navigation=m.state().value("transferNavigation").toMap().value(sourceBatch+":0").toMap();
        QCOMPARE(navigation.size(),1);
        QVERIFY(!navigation.contains(savedSplits.first().toMap().value("allocationId").toString()));
        const auto transferAllocation=savedSplits.last().toMap().value("allocationId").toString();
        QCOMPARE(navigation.value(transferAllocation).toMap().value("arrow").toString(),QString("←"));
        QVERIFY(QMetaObject::invokeMethod(root,"toggleRecord",Q_ARG(QVariant,sourceBatch),Q_ARG(QVariant,0)));
        QTRY_VERIFY(visualItem(window->contentItem(),"splitToggle_0"));
        const auto rowArrowName="ledgerTransferArrow_"+QString::number(m.occurrenceIndex(sourceBatch,0));
        QTRY_VERIFY(visualItem(window->contentItem(),rowArrowName));
        auto* rowArrow=visualItem(window->contentItem(),rowArrowName);
        QTRY_VERIFY(rowArrow->isVisible());
        QCOMPARE(rowArrow->property("text").toString(),QString("←"));
        const auto destinationValue=rowArrow->property("destination");
        const auto rowDestination=destinationValue.metaType()==QMetaType::fromType<QJSValue>()?destinationValue.value<QJSValue>().toVariant().toMap():destinationValue.toMap();
        QCOMPARE(rowDestination,navigation.value(transferAllocation).toMap());
        QVERIFY(rowDestination.value("description").toString().contains("Visa"));
        auto* toggle=visualItem(window->contentItem(),"splitToggle_0");
        QVERIFY(toggle->mapToScene(QPointF(0,0)).x()>=rowArrow->mapToScene(QPointF(rowArrow->width(),0)).x());
        QCOMPARE(toggle->x(),32.0);
        QTest::mouseMove(window,QPoint(2,2));
        auto* arrowBackground=rowArrow->property("background").value<QObject*>();QVERIFY(arrowBackground);
        QTRY_COMPARE(arrowBackground->property("color").value<QColor>().alpha(),0);
        auto* splitBackground=toggle->property("background").value<QObject*>();QVERIFY(splitBackground);
        QTRY_COMPARE(splitBackground->property("color").value<QColor>().alpha(),0);
        if(qEnvironmentVariableIsSet("ISPENTIT_SPLIT_ARROW_CAPTURE")){QTest::qWait(100);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_SPLIT_ARROW_CAPTURE")));}
        QVERIFY(QMetaObject::invokeMethod(rowArrow,"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
        QCOMPARE(m.state().value("accountId").toString(),QString("2"));
        QCOMPARE(selected(m).value("batch").toString(),rowDestination.value("counterpartBatch").toString());
        run(m,"select_account",{{"id","1"}});
        QTRY_VERIFY(visualItem(window->contentItem(),"splitToggle_0"));
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"splitToggle_0"),"clicked"));
        const auto arrowName="splitTransferArrow_"+transferAllocation;
        QTRY_VERIFY(visualItem(window->contentItem(),arrowName));
        auto* splitArrow=visualItem(window->contentItem(),arrowName);
        QTRY_VERIFY(splitArrow->isVisible());
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,splitArrow->mapToScene(QPointF(splitArrow->width()/2,splitArrow->height()/2)).toPoint());
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
        QCOMPARE(m.state().value("accountId").toString(),QString("2"));
        QCOMPARE(selected(m).value("batch").toString(),navigation.value(transferAllocation).toMap().value("counterpartBatch").toString());
        QCOMPARE(selected(m).value("draft").toMap().value("splits").toList().first().toMap().value("categoryDisplay").toString(),QString("Synthetic test [Account]"));
        run(m,"select_account",{{"id","2"}});run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});run(m,"select_account",{{"id","1"}});run(m,"commit",{{"ignoreWarnings",true}});QCOMPARE(m.state().value("committed").toString(),QString("-101.00"));
        run(m,"close");run(m,"open",{{"path",path}});QCOMPARE(m.state().value("transfers").toList().size(),1);
        run(m,"select_account",{{"id","2"}});QCOMPARE(m.state().value("projected").toString(),QString("100.00"));QCOMPARE(m.state().value("committed").toString(),QString("100.00"));
    }
    void unmatchedTransferAcceptanceSummary() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        create(m,dir.path()+"/doc");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"create_account",{{"id","2"},{"name","Visa"},{"currency","CAD"},{"date","2026-01-01"}});
        run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});run(m,"select_account",{{"id","1"}});
        const auto add=[&](const char* link,const char* day,const char* amount){
            run(m,"transfer_manual",{{"link",link},{"operation",m.newIdentity()},{"sequence",m.state().value("transferSequence")},{"destination","2"},{"date",day},{"amount",amount},{"payee","Payment"}});
        };
        const auto unmatchedWarnings=[&]{
            int count=0;
            for(const auto& value:m.state().value("acceptanceWarnings").toList())
                if(value.toMap().value("reason").toString()=="This transfer has not been matched to an imported transaction.")++count;
            return count;
        };
        const auto problemRows=[&]{
            const auto value=root->property("reviewProblemRows");
            return value.metaType()==QMetaType::fromType<QJSValue>()?value.value<QJSValue>().toVariant().toList():value.toList();
        };
        const auto unmatchedProblems=[&]{
            int count=0;
            for(const auto& value:problemRows())
                if(value.toMap().value("reason").toString()=="This transfer has not been matched to an imported transaction.")++count;
            return count;
        };
        add("one","2026-01-02","-10.00");
        QCOMPARE(unmatchedWarnings(),2);QCOMPARE(unmatchedProblems(),0);QCOMPARE(m.state().value("reviewCount").toInt(),0);
        QVERIFY(m.state().value("canIgnoreWarnings").toBool());
        QVERIFY(QMetaObject::invokeMethod(window,"requestCommit"));
        QTRY_VERIFY(root->findChild<QObject*>("acceptanceDialog")->property("visible").toBool());
        QTRY_VERIFY(visualItem(window->contentItem(),"acceptanceWarning_1"));
        QCOMPARE(visualItem(window->contentItem(),"acceptanceWarning_0")->property("text").toString(),QString("Synthetic test. There is 1 unmatched transfer transaction."));
        QCOMPARE(visualItem(window->contentItem(),"acceptanceWarning_1")->property("text").toString(),QString("Visa. There is 1 unmatched transfer transaction."));
        QVERIFY(!visualItem(window->contentItem(),"acceptanceWarning_2"));
        QVERIFY(visualItem(window->contentItem(),"acceptAnyway")->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("acceptanceDialog"),"reject"));
        add("two","2026-01-03","-20.00");
        QCOMPARE(unmatchedWarnings(),4);QCOMPARE(unmatchedProblems(),0);
        QVERIFY(QMetaObject::invokeMethod(window,"requestCommit"));
        QTRY_VERIFY(root->findChild<QObject*>("acceptanceDialog")->property("visible").toBool());
        QTRY_VERIFY(visualItem(window->contentItem(),"acceptanceWarning_1"));
        QCOMPARE(visualItem(window->contentItem(),"acceptanceWarning_0")->property("text").toString(),QString("Synthetic test. There are 2 unmatched transfer transactions."));
        QCOMPARE(visualItem(window->contentItem(),"acceptanceWarning_1")->property("text").toString(),QString("Visa. There are 2 unmatched transfer transactions."));
        QVERIFY(!visualItem(window->contentItem(),"acceptanceWarning_2"));
        run(m,"close");
    }
    void transferWorkflow() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        const auto path=dir.path()+"/doc";create(m,path);
        run(m,"opening",{{"date","2026-01-01"},{"amount","200.00"}});
        run(m,"create_account",{{"id","2"},{"name","Visa"},{"currency","CAD"},{"date","2026-01-01"}});
        run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});run(m,"select_account",{{"id","1"}});
        const auto transfer=[&](QString action,QVariantMap args={},bool success=true){args["link"]="test-link";args["sequence"]=m.state().value("transferSequence");args["operation"]=m.newIdentity();run(m,action,args,success);};
        transfer("transfer_manual",{{"destination","2"},{"date","2026-01-02"},{"amount","-(1200/3)/4"},{"payee","Payment"}});
        QCOMPARE(m.state().value("committed").toString(),QString("200.00"));QCOMPARE(m.state().value("projected").toString(),QString("100.00"));
        transfer("transfer_commit",{},false);transfer("transfer_accept");transfer("transfer_commit");
        run(m,"query",{{"filter","Payment"},{"projected",true}});
        const auto link=m.state().value("transfers").toList().first().toMap();
        QVERIFY(QMetaObject::invokeMethod(root,"showCounterpart",Q_ARG(QVariant,link),Q_ARG(QVariant,false)));
        QTRY_VERIFY(!m.busy());QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("accountId").toString(),QString("2"));QVERIFY(selected(m).value("localTransfer").toBool());
        QCOMPARE(m.state().value("committed").toString(),QString("0.00"));QVERIFY(m.state().value("transfers").toList().first().toMap().value("protected").toBool());
        transfer("transfer_accept");transfer("transfer_commit");
        const auto source=fixture(dir.path(),"D3/1/2026\nT100\nPBank payment\nL[Checking]\n^\n");
        run(m,"import",{{"path",source},{"profile","DMY"}});const auto batch=selected(m).value("batch");
        run(m,"transfer_candidates",{{"link","test-link"}});QCOMPARE(m.state().value("transferCandidates").toList().size(),1);
        transfer("transfer_match",{{"batch",batch},{"ordinal",0},{"allocation","source-0"}});
        QCOMPARE(m.state().value("projected").toString(),QString("100.00"));QVERIFY(m.state().value("transfers").toList().first().toMap().value("evidenced").toBool());
        endUndoSession(m);run(m,"discard",{{"token",m.state().value("rollback").toMap().value("token")}});QVERIFY(!m.state().value("transfers").toList().first().toMap().value("proposed").toBool());
        run(m,"import",{{"path",source},{"profile","DMY"}});
        transfer("transfer_match",{{"allocation","source-0"}});run(m,"commit");
        QCOMPARE(m.state().value("committed").toString(),QString("100.00"));QCOMPARE(m.state().value("newTransactions").toInt(),0);
        run(m,"select_account",{{"id","1"}});QCOMPARE(m.state().value("filter").toString(),QString()); // Closing clears session navigation.
        QVERIFY(!root->findChild<QObject*>("transferDialog"));
        run(m,"close");run(m,"open",{{"path",path}});QCOMPARE(m.state().value("committed").toString(),QString("100.00"));
        QVERIFY(QMetaObject::invokeMethod(root,"mergeSelected"));
        QCOMPARE(root->property("mergeHint").toString(),QString("Select one transaction, then choose Link to other account."));
        run(m,"transfer_manual",{{"link","clear-link"},{"operation","create-clear"},{"sequence",m.state().value("transferSequence")},{"destination","2"},{"date","2026-01-04"},{"amount","-1.00"}});
        run(m,"inspect",{{"batch","~transfer-clear-link-origin"},{"ordinal",0}});
        run(m,"transfer_clear",{{"link","clear-link"},{"operation","clear"},{"sequence",m.state().value("transferSequence")}});
        QVERIFY(m.state().value("active").toBool());QVERIFY(selected(m).isEmpty());QCOMPARE(m.state().value("projected").toString(),QString("100.00"));
    }
    void contextCategoryTransfer() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        create(m,dir.path()+"/doc");
        run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"create_account",{{"id","2"},{"name","Wise"},{"currency","CAD"},{"date","2026-01-01"}});
        run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});run(m,"select_account",{{"id","1"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2/2/2026\nT-100\nPTransfer\n^\nD3/2/2026\nT-7\nPOther\n^\n")},{"profile","DMY"}});
        const auto batch=selected(m).value("batch").toString();
        run(m,"inspect",{{"batch",batch},{"ordinal",1}});
        run(m,"select",{{"row",m.occurrenceIndex(batch,0)}});
        const auto choices=root->property("ledgerCategoryChoices").value<QJSValue>().toVariant().toList();int wise=-1,current=-1;
        for(int i=0;i<choices.size();++i){const auto c=choices[i].toMap();if(c.value("accountId").toString()=="2")wise=i;if(c.value("accountId").toString()=="1")current=i;}
        QVERIFY(wise>=0);QVERIFY(current>=0);
        auto choose=[&](int index){return QMetaObject::invokeMethod(root,"chooseLedgerCategory",Q_ARG(QVariant,choices[index]));};
        run(m,"select",{{"row",m.occurrenceIndex(batch,1)},{"toggle",true}});
        QVERIFY(choose(wise));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
        QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("transfers").toList().size(),2);
        QVERIFY(m.state().value("linkedRows").toMap().isEmpty());
        QCOMPARE(m.rowRecord(m.occurrenceIndex(batch,0)).value("category").toString(),QString("Wise [Account]"));
        for(int count=1;count<=2;++count){
            run(m,"select",{{"row",m.occurrenceIndex(batch,0)}});if(count==2)run(m,"select",{{"row",m.occurrenceIndex(batch,1)},{"toggle",true}});
            QVERIFY(choose(0));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
            QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
            QCOMPARE(m.rowRecord(m.occurrenceIndex(batch,0)).value("category").toString(),QString("Uncategorized"));
            run(m,"select_account",{{"id","2"}});QCOMPARE(m.state().value("balance").toString(),count==1?QString("7.00"):QString("0.00"));
            run(m,"undo_transfer_assignment");QCOMPARE(m.state().value("balance").toString(),QString("107.00"));
            run(m,"select_account",{{"id","1"}});QCOMPARE(m.rowRecord(m.occurrenceIndex(batch,0)).value("category").toString(),QString("Wise [Account]"));
        }
        run(m,"select_account",{{"id","2"}});
        QCOMPARE(m.state().value("balance").toString(),QString("107.00"));
        QVERIFY(m.state().value("canUndoTransferAssignment").toBool());
        QVERIFY(m.state().value("canUndoReview").toBool());
        QVERIFY(!root->findChild<QObject*>("undoTransferAssignment"));
        QVERIFY(!root->findChild<QObject*>("undoEdit"));
        auto* duplicateBar=root->findChild<QObject*>("ledgerDuplicateBar");QVERIFY(duplicateBar);QVERIFY(!duplicateBar->property("visible").toBool());
        auto* ledger=qobject_cast<QQuickItem*>(root->findChild<QObject*>("durableLedger"));QVERIFY(ledger);ledger->forceActiveFocus();QTest::keySequence(qobject_cast<QQuickWindow*>(root),QKeySequence::Undo);
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("confirmActionUndo"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
        QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));QCOMPARE(m.state().value("balance").toString(),QString("0.00"));
        run(m,"select_account",{{"id","1"}});QCOMPARE(m.state().value("balance").toString(),QString("-107.00"));
        run(m,"import",{{"path",fixture(dir.path(),"D4/2/2026\nT-7\nPSplit\nSFirst\n$-3\nSSecond\n$-4\n^\n")},{"profile","DMY"}});
        const auto splitBatch=selected(m).value("batch").toString();
        run(m,"select",{{"row",m.occurrenceIndex(splitBatch,0)}});
        QVERIFY(choose(wise));
        auto* dialog=root->findChild<QObject*>("bulkCategoryDialog");QVERIFY(dialog);QVERIFY(dialog->property("visible").toBool());
        auto* splitChoice=visualItem(qobject_cast<QQuickWindow*>(root)->contentItem(),"ledgerCategorySplit_1");QVERIFY(splitChoice);
        QVERIFY(QMetaObject::invokeMethod(splitChoice,"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        run(m,"select_account",{{"id","2"}});QCOMPARE(m.state().value("balance").toString(),QString("4.00"));
        run(m,"undo_transfer_assignment");QCOMPARE(m.state().value("balance").toString(),QString("0.00"));
    }
    void transferManagementUi() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        auto* shortcut=root->findChild<QObject*>("mergeShortcut");QVERIFY(shortcut);
        QCOMPARE(shortcut->property("sequence").toString(),QString("Alt+L"));
        QVERIFY(root->findChild<QObject*>("mergeSelection"));
        const auto path=dir.path()+"/doc";create(m,path);
        run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"create_account",{{"id","2"},{"name","Visa"},{"currency","CAD"},{"date","2026-01-01"}});
        run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});run(m,"select_account",{{"id","1"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2/2/2026\nT-100\nPChecking pay\n^\n")},{"profile","DMY"}});
        const auto checkingBatch=selected(m).value("batch").toString();QVERIFY(!checkingBatch.isEmpty());
        const auto chooseImported=[&]{
            run(m,"select",{{"row",m.occurrenceIndex(selected(m).value("batch").toString(),selected(m).value("ordinal").toInt())}});
        };
        chooseImported();
        QCOMPARE(m.state().value("selectionCount").toInt(),1);
        QVERIFY(QMetaObject::invokeMethod(root,"mergeSelected"));
        QCOMPARE(root->property("mergeHint").toString(),QString("Choose the transaction in the other account, then choose Link to other account again"));
        run(m,"select_account",{{"id","2"}});
        run(m,"import",{{"path",fixture(dir.path(),"D3/2/2026\nT100\nPVisa pay\n^\n")},{"profile","DMY"}});
        chooseImported();
        QVERIFY(QMetaObject::invokeMethod(root,"mergeSelected"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
        QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("transfers").toList().size(),1);
        bool merged=false;for(const auto& item:m.state().value("transferJournal").toList())if(item.toMap().value("action").toString()=="Merge")merged=true;
        QVERIFY(merged);
        auto* mergePreview=root->findChild<QObject*>("mergePreview");QVERIFY(mergePreview);QVERIFY(!mergePreview->property("visible").toBool());
        QVERIFY(!root->findChild<QObject*>("transferDialog"));
        QVERIFY(!root->findChild<QObject*>("transferJournalRepeater"));
        QVERIFY(QMetaObject::invokeMethod(root,"navigate",Q_ARG(QVariant,"ledger")));
        const auto findArrow=[&](const QString& name)->QQuickItem* {
            const auto find=[](auto&& self,QQuickItem* item,const QString& key)->QQuickItem* {
                if(item->objectName()==key)return item;
                for(auto* child:item->childItems())if(auto* found=self(self,child,key))return found;
                return nullptr;
            };
            return find(find,qobject_cast<QQuickWindow*>(root)->contentItem(),name);
        };
        const auto visaBatch=selected(m).value("batch").toString();
        const auto incomingName="ledgerTransferArrow_"+QString::number(m.occurrenceIndex(visaBatch,0));
        QTRY_VERIFY(findArrow(incomingName));
        QTRY_VERIFY(findArrow(incomingName)->isVisible());
        QCOMPARE(findArrow(incomingName)->property("text").toString(),QString("→"));
        if(qEnvironmentVariableIsSet("ISPENTIT_TRANSFER_CAPTURE")){QTest::qWait(150);QVERIFY(qobject_cast<QQuickWindow*>(root)->grabWindow().save(qEnvironmentVariable("ISPENTIT_TRANSFER_CAPTURE")));}
        QVERIFY(QMetaObject::invokeMethod(findArrow(incomingName),"clicked"));
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
        QCOMPARE(m.state().value("accountId").toString(),QString("1"));
        QCOMPARE(selected(m).value("batch").toString(),checkingBatch);
        QCOMPARE(m.state().value("selectionCount").toInt(),1);
        const auto outgoingName="ledgerTransferArrow_"+QString::number(m.occurrenceIndex(checkingBatch,0));
        QTRY_VERIFY(findArrow(outgoingName));
        QTRY_VERIFY(findArrow(outgoingName)->isVisible());
        QCOMPARE(findArrow(outgoingName)->property("text").toString(),QString("←"));
        QVERIFY(QMetaObject::invokeMethod(findArrow(outgoingName),"clicked"));
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
        QCOMPARE(m.state().value("accountId").toString(),QString("2"));
        QCOMPARE(selected(m).value("batch").toString(),visaBatch);
        QCOMPARE(m.state().value("selectionCount").toInt(),1);
        run(m,"select_account",{{"id","1"}});run(m,"commit");
        run(m,"inspect",{{"batch",checkingBatch},{"ordinal",0}});
        QVERIFY(selected(m).value("committed").toBool());QVERIFY(selected(m).value("canCorrect").toBool());QVERIFY(!selected(m).value("editable").toBool());
        auto dated=selected(m).value("draft").toMap();dated["kind"]="correct";dated["date"]="2026-11-20";
        run(m,"preview_change",dated);
        QVERIFY(m.state().value("changePreview").toMap().value("balanceImpact").toString().contains("remains"));
        QCOMPARE(m.state().value("committed").toString(),QString("-100.00"));
        auto* changeDialog=root->findChild<QObject*>("committedChangePreview");QVERIFY(changeDialog);QTRY_VERIFY(changeDialog->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("cancelCommittedChange"),"clicked"));
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QTRY_VERIFY(!changeDialog->property("visible").toBool());
        run(m,"import",{{"path",fixture(dir.path(),"D5/2/2026\nT-7\nPUnlinked\n^\n")},{"profile","DMY"}});
        auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        const auto visual=[](auto&& self,QQuickItem* item,const QString& name)->QQuickItem*{if(item->objectName()==name)return item;for(auto* child:item->childItems())if(auto* found=self(self,child,name))return found;return nullptr;};
        QTRY_VERIFY(visual(visual,window->contentItem(),"splitCategory_0"));
        auto* category=visual(visual,window->contentItem(),"splitCategory_0");category->forceActiveFocus();
        category->setProperty("text","Visa");QVERIFY(QMetaObject::invokeMethod(category,"textEdited"));
        QTest::keyClick(window,Qt::Key_Return);QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
        QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        int generated=0,named=0;
        for(const auto& item:m.state().value("transfers").toList()){
            const auto batch=item.toMap().value("counterpartBatch").toString();
            if(batch.startsWith("~transfer-"))++generated;else ++named;
        }
        QCOMPARE(generated,1);QCOMPARE(named,1);
        bool retargeted=false;for(const auto& item:m.state().value("transferJournal").toList())if(item.toMap().value("action").toString()=="Change destination")retargeted=true;
        QVERIFY(retargeted);
        QVERIFY(!root->findChild<QObject*>("transferDialog"));
    }
    void committedMergePreview() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        const auto path=dir.path()+"/doc";
        run(m,"create",{{"path",path},{"protected",false},{"name","Checking"},{"currency","CAD"}});
        run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"create_account",{{"id","2"},{"name","Visa"},{"currency","CAD"},{"date","2026-01-01"}});
        run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});run(m,"select_account",{{"id","1"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2/2/2026\nT-100\nPChecking pay\n^\n")},{"profile","DMY"}});
        run(m,"transfer_from_draft",{{"operation","retire-link-op"},{"sequence",m.state().value("transferSequence")},{"link","retire-link"},{"destination","2"},{"allocation","source-0"}});
        run(m,"select_account",{{"id","2"}});
        run(m,"transfer_accept",{{"operation","accept-visa"},{"sequence",m.state().value("transferSequence")},{"link","retire-link"}});
        run(m,"transfer_commit",{{"operation","commit-visa"},{"sequence",m.state().value("transferSequence")},{"link","retire-link"}});
        QCOMPARE(m.state().value("committed").toString(),QString("100.00"));
        run(m,"import",{{"path",fixture(dir.path(),"D3/2/2026\nT100\nPVisa pay\n^\n")},{"profile","DMY"}});
        const auto visa=selected(m).value("batch").toString();QVERIFY(!visa.isEmpty());
        const auto merge=[&](const char* operation){
            run(m,"transfer_merge",{{"operation",operation},{"sequence",m.state().value("transferSequence")},{"link","retire-link"},
                {"leftAccount","2"},{"leftBatch","~transfer-retire-link-destination"},{"leftOrdinal",0},{"leftAllocation","generated"},
                {"rightAccount","2"},{"rightBatch",visa},{"rightOrdinal",0},{"rightAllocation","source-0"}});
        };
        merge("merge-generated");
        auto* dialog=root->findChild<QObject*>("mergePreview");QVERIFY(dialog);QTRY_VERIFY(dialog->property("visible").toBool());
        const auto note=root->findChild<QObject*>("mergePreviewNote")->property("text").toString();
        QVERIFY(note.contains("Visa"));QVERIFY(note.contains("Checking"));
        QCOMPARE(m.state().value("committed").toString(),QString("100.00"));
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("cancelMerge"),"clicked"));
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QVERIFY(m.state().value("transferMergePreview").toMap().value("id").toString().isEmpty());
        QCOMPARE(m.state().value("committed").toString(),QString("100.00"));
        merge("merge-generated-again");
        QTRY_VERIFY(dialog->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("confirmMerge"),"clicked"));
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QTRY_VERIFY(!dialog->property("visible").toBool());
        QCOMPARE(m.state().value("committed").toString(),QString("0.00"));
        run(m,"select_account",{{"id","1"}});QCOMPARE(m.state().value("committed").toString(),QString("0.00"));
    }
    void accountOutcomeRecovery() {
        for(const auto fault:{OutcomeGateway::before,OutcomeGateway::after,OutcomeGateway::unknown}) {
            QTemporaryDir dir;auto gateway=std::make_unique<OutcomeGateway>();auto* seam=gateway.get();ImportModel m(std::move(gateway));
            const auto path=dir.path()+"/doc";create(m,path);seam->fault=fault;
            run(m,"create_account",{{"id","2"},{"name","Savings"},{"currency","CAD"},{"date","2026-01-01"}},fault==OutcomeGateway::after);
            if(fault==OutcomeGateway::unknown){QVERIFY(!m.state().value("active").toBool());QVERIFY(m.error().contains("could not be confirmed"));}
            else {QVERIFY(m.state().value("active").toBool());run(m,"close");}
            seam->fault=OutcomeGateway::none;seam->attempted=false;run(m,"open",{{"path",path}});
            QCOMPARE(m.state().value("accounts").toList().size(),fault==OutcomeGateway::before?1:2);
        }
        QTemporaryDir dir;auto gateway=std::make_unique<OutcomeGateway>();auto* seam=gateway.get();ImportModel m(std::move(gateway));
        const auto path=dir.path()+"/doc";create(m,path);seam->failAccountRefresh=true;
        run(m,"create_account",{{"id","2"},{"name","Savings"},{"currency","CAD"},{"date","2026-01-01"}},false);
        QVERIFY(!m.state().value("active").toBool());QVERIFY(m.error().contains("created"));
        seam->failAccountRefresh=false;run(m,"open",{{"path",path}});QCOMPARE(m.state().value("accounts").toList().size(),2);
        seam->failAccountSelection=true;
        run(m,"create_account",{{"id","3"},{"name","Another"},{"currency","CAD"},{"date","2026-01-01"}},false);
        QVERIFY(!m.state().value("active").toBool());QVERIFY(m.error().contains("created"));
        seam->failAccountSelection=false;run(m,"open",{{"path",path}});QCOMPARE(m.state().value("accounts").toList().size(),3);
    }
    void accounts() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        const auto path=dir.path()+"/doc";create(m,path);
        run(m,"opening",{{"date","2026-01-01"},{"amount","100.00"}});
        const auto source=fixture(dir.path(),"D1/5/2026\nT-10\nPSynthetic\n^\n");
        run(m,"import",{{"path",source},{"profile","DMY"}});const auto original=selected(m).value("batch").toString();
        run(m,"create_account",{{"id","2"},{"name","Japan"},{"currency","JPY"},{"date","2026-01-01"}});
        QCOMPARE(m.state().value("accountId").toString(),QString("2"));QCOMPARE(m.state().value("accounts").toList().size(),2);
        QCOMPARE(m.state().value("currency").toString(),QString("JPY"));QVERIFY(selected(m).isEmpty());QCOMPARE(m.rowCount(),1);
        run(m,"opening",{{"date","2026-01-01"},{"amount","500"}});run(m,"import",{{"path",source},{"profile","DMY"}});
        QCOMPARE(m.state().value("projected").toString(),QString("490"));
        root->setProperty("dirty",true);
        QVERIFY(QMetaObject::invokeMethod(root,"chooseAccount",Q_ARG(QVariant,QString("1"))));
        auto* dialog=root->findChild<QObject*>("unsavedDialog");QVERIFY(dialog);QTRY_VERIFY(dialog->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("guardStay"),"clicked"));QCOMPARE(m.state().value("accountId").toString(),QString("2"));
        QVERIFY(QMetaObject::invokeMethod(root,"chooseAccount",Q_ARG(QVariant,QString("1"))));
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("guardDiscard"),"clicked"));QTRY_VERIFY(!m.busy());
        QCOMPARE(m.state().value("accountId").toString(),QString("1"));QCOMPARE(m.state().value("projected").toString(),QString("90.00"));
        QCOMPARE(m.state().value("pending").toMap().value("id").toString(),original);QCOMPARE(selected(m).value("batch").toString(),original);
        QVERIFY(QMetaObject::invokeMethod(root,"traverseNavigation",Q_ARG(QVariant,-1)));QTRY_VERIFY(!m.busy());QCOMPARE(m.state().value("accountId").toString(),QString("2"));
        QVERIFY(QMetaObject::invokeMethod(root,"traverseNavigation",Q_ARG(QVariant,1)));QTRY_VERIFY(!m.busy());QCOMPARE(m.state().value("accountId").toString(),QString("1"));
        run(m,"commit");run(m,"select_account",{{"id","2"}});QCOMPARE(m.state().value("committed").toString(),QString("490"));QCOMPARE(m.state().value("newTransactions").toInt(),0);
        run(m,"close");run(m,"open",{{"path",path}});QCOMPARE(m.state().value("committed").toString(),QString("90.00"));
        run(m,"select_account",{{"id","2"}});QCOMPARE(m.state().value("committed").toString(),QString("490"));
        if(qEnvironmentVariableIsSet("ISPENTIT_ACCOUNTS_SCREENSHOT")){QTest::qWait(150);auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_ACCOUNTS_SCREENSHOT")));}
        auto* add=root->findChild<QObject*>("newAccount");QVERIFY(add);QVERIFY(QMetaObject::invokeMethod(add,"clicked"));
        auto* name=root->findChild<QObject*>("newAccountName");QVERIFY(name);QTRY_VERIFY(name->property("visible").toBool());name->setProperty("text","Savings");
        QVERIFY(QMetaObject::invokeMethod(name,"accepted"));QTRY_VERIFY(!m.busy());QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("accounts").toList().size(),3);QCOMPARE(m.state().value("currency").toString(),QString("CAD"));QCOMPARE(m.state().value("opening").toString(),QString("0.00"));QVERIFY(!m.state().value("confirmed").toBool());
    }
    void linkedDeletionDialog() {
        QTemporaryDir dir;const auto path=dir.path()+"/doc";
        {const Currency cad("CAD");auto seed=storage::document_gateway();seed->create(path.toStdString(),true,"test","Checking",cad,"2026-01-01");auto& store=seed->repository();store.create_account(2,"Savings",cad,"2026-01-01");store.ingest("out","!Type:Bank\nD01/01/2026\nT-10\nPPayment\n^\n",qif::DateOrder::dmy);
        const auto row=store.row({"out",0});app::TransferRequest r{};r.action=app::TransferAction::retarget;r.mode=1;r.link="link";r.kept="kept";r.expected_sequence=store.transfer_sequence();r.batch_revision=store.batches().front().revision;
        r.left=transfers::AllocationFact{{1,{"out",0},row.draft->transaction.allocations().front().identity},Money(-1000,cad),row.draft->date,transfers::State::draft,true};r.generated=transfers::Endpoint{2,{"~transfer-link",0},"generated"};r.generated_currency=cad.definition_id();app::OperationContext c;store.assign_transfer_batch("assign",{r},c);store.ingest("spend","!Type:Bank\nD02/01/2026\nT-4.00\nPCoffee\n^\n",qif::DateOrder::dmy);store.accept_all("accept",true);}
        ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        run(m,"unlock",{{"path",path},{"password","test"}});QCOMPARE(m.state().value("balance").toString(),QString("-14.00"));
        int payment=-1;for(int i=0;i<m.rowCount();++i)if(m.rowRecord(i).value("payee").toString()=="Payment")payment=i;QVERIFY(payment>=0);
        run(m,"select",{{"row",payment}});
        auto* dialog=root->findChild<QObject*>("deleteSelectionDialog");auto* confirm=root->findChild<QObject*>("confirmDeleteSelection");auto* count=root->findChild<QObject*>("deleteSelectionCount");auto* skipped=root->findChild<QObject*>("deleteSelectionSkipped");QVERIFY(dialog && confirm && count && skipped);
        auto* keep=root->findChild<QObject*>("confirmKeepLinkedEntry");
        auto* both=root->findChild<QObject*>("confirmDeleteBothEntries");
        QVERIFY(keep && both);
        QVERIFY(QMetaObject::invokeMethod(root,"removeSelected"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QTRY_VERIFY(dialog->property("visible").toBool());
        QVERIFY(keep->property("visible").toBool() && both->property("visible").toBool());
        QCOMPARE(m.state().value("deletionPreview").toMap().value("otherAccount").toString(),QString("Savings"));
        QVERIFY(QMetaObject::invokeMethod(dialog,"close"));
        QVERIFY(!dialog->property("visible").toBool());QCOMPARE(m.state().value("balance").toString(),QString("-14.00"));
        QVERIFY(QMetaObject::invokeMethod(root,"removeSelected"));QTRY_VERIFY(dialog->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(keep,"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("balance").toString(),QString("-4.00"));
        run(m,"select_account",{{"id","2"}});
        QCOMPARE(m.state().value("balance").toString(),QString("10.00"));
        run(m,"undo_edit");
        QCOMPARE(m.state().value("balance").toString(),QString("10.00"));
        int incoming=-1;for(int i=0;i<m.rowCount();++i)if(m.rowRecord(i).value("batch").toString()=="~transfer-link")incoming=i;
        QVERIFY(incoming>=0);
        run(m,"select",{{"row",incoming}});
        QVERIFY(QMetaObject::invokeMethod(root,"removeSelected"));QTRY_VERIFY(dialog->property("visible").toBool());
        QCOMPARE(m.state().value("deletionPreview").toMap().value("otherAccount").toString(),QString("Checking"));
        QVERIFY(m.state().value("deletionPreview").toMap().value("otherImported").toBool());
        QVERIFY(QMetaObject::invokeMethod(both,"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("balance").toString(),QString("0.00"));
        run(m,"select_account",{{"id","1"}});QCOMPARE(m.state().value("balance").toString(),QString("-4.00"));
        run(m,"undo_edit");QCOMPARE(m.state().value("balance").toString(),QString("-14.00"));
        run(m,"select",{{"mode","all"}});QVERIFY(QMetaObject::invokeMethod(root,"removeSelected"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QTRY_VERIFY(dialog->property("visible").toBool());
        QCOMPARE(count->property("text").toString(),QString("Delete 1 transaction?"));
        QCOMPARE(skipped->property("text").toString(),QString("1 linked transaction stays in this account."));
        QCOMPARE(m.state().value("deletionPreview").toMap().value("links").toInt(),0);
        QCOMPARE(m.state().value("deletionPreview").toMap().value("skipped").toInt(),1);
        QCOMPARE(m.state().value("deletionPreview").toMap().value("removed").toInt(),1);
        QVERIFY(QMetaObject::invokeMethod(confirm,"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("balance").toString(),QString("-10.00"));
        QCOMPARE(root->property("workspaceFeedback").toString(),QString("Deleted 1 transaction. 1 linked transaction stays in this account."));
        run(m,"undo_edit");QCOMPARE(m.state().value("balance").toString(),QString("-14.00"));
        run(m,"select_account",{{"id","2"}});QCOMPARE(m.state().value("balance").toString(),QString("10.00"));run(m,"close");
    }
    void selectionShortcuts() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        create(m,dir.path()+"/doc");QVERIFY(QTest::qWaitForWindowExposed(window));
        auto* ledger=root->findChild<QQuickItem*>("durableLedger");QVERIFY(ledger);
        const auto keys=[&](bool clear, int expectedCount){
            QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
            ledger->forceActiveFocus();
            if(auto* row=visualItem(window->contentItem(),"ledgerRow_0"))row->forceActiveFocus();
            QTRY_VERIFY(window->activeFocusItem()==ledger ||
                (window->activeFocusItem() && window->activeFocusItem()->property("ledgerSelectionRow").toBool()));
            QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
            QSignalSpy completed(&m,&ImportModel::completed);
            QTest::keyClick(window,Qt::Key_A,clear?Qt::ControlModifier|Qt::ShiftModifier:Qt::ControlModifier);
            QTRY_VERIFY_WITH_TIMEOUT(!completed.empty() && !m.busy(),10000);
            QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
            QCOMPARE(completed.first().at(0).toString(), "select");
            QCOMPARE(m.state().value("selectionCount").toInt(), expectedCount);
        };
        keys(false, 0); if (QTest::currentTestFailed()) return; // Opening only.
        run(m,"import",{{"path",fixture(dir.path(),"D1/1/2026\nT-1\nPKeep one\n^\nD2/1/2026\nT-2\nPKeep two\n^\nD3/1/2026\nT-3\nPOther\n^\n")},{"profile","DMY"}});
        const auto batch=selected(m).value("batch").toString();
        keys(false, 3); if (QTest::currentTestFailed()) return;
        for(const auto& id:m.state().value("selection").toList())QVERIFY(!id.toMap().value("batch").toString().isEmpty());
        auto* search=root->findChild<QQuickItem*>("ledgerSearch");auto* apply=root->findChild<QObject*>("applyFilter");auto* clear=root->findChild<QObject*>("clearFilter");QVERIFY(search && apply && clear);
        search->setProperty("text","Keep");QVERIFY(QMetaObject::invokeMethod(apply,"clicked"));QTRY_VERIFY(!m.busy());
        keys(false, 2); if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(clear,"clicked"));QTRY_VERIFY(!m.busy());QCOMPARE(m.state().value("selectionCount").toInt(),2);
        search->setProperty("text","Other");QVERIFY(QMetaObject::invokeMethod(apply,"clicked"));QTRY_VERIFY(!m.busy());
        keys(true, 0); if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(clear,"clicked"));QTRY_VERIFY(!m.busy());QCOMPARE(m.state().value("selectionCount").toInt(),0);
        search->setProperty("text","No matches");QVERIFY(QMetaObject::invokeMethod(apply,"clicked"));QTRY_VERIFY(!m.busy());
        keys(false, 0); if (QTest::currentTestFailed()) return;
        QVERIFY(QMetaObject::invokeMethod(clear,"clicked"));QTRY_VERIFY(!m.busy());
        run(m,"inspect",{{"batch",batch},{"ordinal",0}});
        auto* payee=root->findChild<QQuickItem*>("durablePayee");QVERIFY(payee);
        payee->setProperty("text","Unsaved name");QVERIFY(QMetaObject::invokeMethod(payee,"textEdited"));QVERIFY(root->property("dirty").toBool());
        keys(false, 3); if (QTest::currentTestFailed()) return;
        keys(true, 0); if (QTest::currentTestFailed()) return;
        QCOMPARE(payee->property("text").toString(),"Unsaved name");QVERIFY(root->property("dirty").toBool());QCOMPARE(selected(m).value("ordinal").toInt(),0);
        auto* unsaved=root->findChild<QObject*>("unsavedDialog");QVERIFY(unsaved);QVERIFY(!unsaved->property("visible").toBool());
        payee->forceActiveFocus();QTest::keyClick(window,Qt::Key_A,Qt::ControlModifier);
        QCOMPARE(payee->property("selectedText").toString(),"Unsaved name");QCOMPARE(m.state().value("selectionCount").toInt(),0);
        QTest::keyClick(window,Qt::Key_A,Qt::ControlModifier|Qt::ShiftModifier);QCOMPARE(m.state().value("selectionCount").toInt(),0);
        search->forceActiveFocus();search->setProperty("text","Search text");QTest::keyClick(window,Qt::Key_A,Qt::ControlModifier);
        QCOMPARE(search->property("selectedText").toString(),"Search text");QCOMPARE(m.state().value("selectionCount").toInt(),0);
        ledger->forceActiveFocus();QVERIFY(QMetaObject::invokeMethod(unsaved,"open"));QTRY_VERIFY(unsaved->property("visible").toBool());
        QTest::keyClick(window,Qt::Key_A,Qt::ControlModifier);QCOMPARE(m.state().value("selectionCount").toInt(),0);
        QVERIFY(QMetaObject::invokeMethod(unsaved,"close"));QTRY_VERIFY(!unsaved->property("visible").toBool());QVERIFY(QMetaObject::invokeMethod(root,"discardEditor",Q_ARG(QVariant,QVariant())));
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy() && !root->property("dirty").toBool(),30000);
        payee->forceActiveFocus();
        QTRY_VERIFY(payee->hasActiveFocus());
        payee->setProperty("text","Saved name");
        QVERIFY(QMetaObject::invokeMethod(payee,"textEdited"));
        QVERIFY(QMetaObject::invokeMethod(root,"saveEditor"));
        QTRY_VERIFY(!m.busy());
        QVERIFY(m.state().value("canUndoEdit").toBool());
        // Save restores editor focus after the model becomes idle. Let that
        // finish before moving focus to the ledger for the next shortcut.
        QTRY_VERIFY(payee->hasActiveFocus());
        keys(false, 3); if (QTest::currentTestFailed()) return;
        keys(true, 0); if (QTest::currentTestFailed()) return;
        QVERIFY(m.state().value("canUndoEdit").toBool());
        run(m,"undo_edit");
        QCOMPARE(selected(m).value("draft").toMap().value("payee").toString(),"Keep one");
        run(m,"close");
    }
    void largeSelection() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        create(m,dir.path()+"/doc");QVERIFY(QTest::qWaitForWindowExposed(window));
        QByteArray rows="!Type:Bank\n";
        for(int i=0;i<4100;++i)rows+="D1/1/2026\nT-"+QByteArray::number(i+1)+"\nPRow "+QByteArray::number(i)+"\n^\n";
        run(m,"import",{{"path",fixture(dir.path(),rows)},{"profile","DMY"}});
        const auto batch=selected(m).value("batch").toString();
        run(m,"select",{{"row",m.occurrenceIndex(batch,0)}});
        run(m,"select",{{"row",m.occurrenceIndex(batch,4098)},{"range",true}});
        QCOMPARE(m.state().value("selectionCount").toInt(),4099);
        run(m,"select",{{"row",m.occurrenceIndex(batch,4099)},{"toggle",true}});
        QCOMPARE(m.state().value("selectionCount").toInt(),4100);
        const auto ids=m.state().value("selection").toList();
        run(m,"query",{{"filter","Row 4099"},{"projected",true}});
        run(m,"query",{{"filter",""},{"projected",true},{"restoreSelectionIds",ids},{"sort",1},{"descending",true}});
        QCOMPARE(m.state().value("selectionCount").toInt(),4100);
        auto* ledger=window->findChild<QQuickItem*>("durableLedger");QVERIFY(ledger);ledger->forceActiveFocus();QTRY_VERIFY(window->activeFocusItem()==ledger || (window->activeFocusItem() && window->activeFocusItem()->property("ledgerSelectionRow").toBool()));
        QTest::keyClick(window,Qt::Key_A,Qt::ControlModifier|Qt::ShiftModifier);QTRY_COMPARE(m.state().value("selectionCount").toInt(),0);QTRY_VERIFY(!m.busy());
        ledger->forceActiveFocus();QTest::keyClick(window,Qt::Key_A,Qt::ControlModifier);QTRY_COMPARE(m.state().value("selectionCount").toInt(),4100);QTRY_VERIFY(!m.busy());
        run(m,"close");
    }
    void bulkInteractions() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        const auto path=dir.path()+"/doc";create(m,path);if(!m.state().value("bulkSupported").toBool())QSKIP("Bulk format is not enabled");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        const auto source=fixture(dir.path(),"D1/5/2026\nT-10.00\nPSplit\nSFood\nERefund\n$2.00\nSTravel\nEFare\n$-12.00\n^\nD2/5/2026\nT20.00\nPIncome\n^\n");
        run(m,"import",{{"path",source},{"profile","DMY"}});const auto batch=m.state().value("batches").toList().front().toMap().value("id").toString();
        run(m,"select",{{"row",m.occurrenceIndex(batch,0)}});run(m,"preview_bulk",{{"kind","remove"}},false);QVERIFY(m.state().value("active").toBool());
        run(m,"commit");run(m,"select",{{"row",m.occurrenceIndex(batch,0)}});run(m,"select",{{"row",m.occurrenceIndex(batch,1)},{"range",true}});
        QCOMPARE(m.state().value("selectionCount").toInt(),2);
        auto* search=root->findChild<QQuickItem*>("ledgerSearch");QVERIFY(search);
        auto* applyFilter=root->findChild<QObject*>("applyFilter");auto* clearFilter=root->findChild<QObject*>("clearFilter");QVERIFY(applyFilter && clearFilter);
        search->setProperty("text","Income");QVERIFY(QMetaObject::invokeMethod(applyFilter,"clicked"));QTRY_VERIFY(!m.busy());
        QVERIFY(QMetaObject::invokeMethod(clearFilter,"clicked"));QTRY_VERIFY(!m.busy());QCOMPARE(m.state().value("selectionCount").toInt(),2);
        search->setProperty("text","Income");QVERIFY(QMetaObject::invokeMethod(applyFilter,"clicked"));QTRY_VERIFY(!m.busy());
        QVERIFY(QMetaObject::invokeMethod(root,"selectLedgerRow",Q_ARG(QVariant,0),Q_ARG(QVariant,0)));QTRY_VERIFY(!m.busy());
        QVERIFY(QMetaObject::invokeMethod(clearFilter,"clicked"));QTRY_VERIFY(!m.busy());QCOMPARE(m.state().value("selectionCount").toInt(),1);QCOMPARE(m.state().value("selection").toList()[0].toMap().value("ordinal").toInt(),1);
        auto* ledger=root->findChild<QQuickItem*>("durableLedger");QVERIFY(ledger);ledger->forceActiveFocus();QTest::keyClick(window,Qt::Key_End);QTRY_VERIFY(!m.busy());QTest::keyClick(window,Qt::Key_Up,Qt::ShiftModifier);QTRY_VERIFY(!m.busy());QCOMPARE(m.state().value("selectionCount").toInt(),2);
        run(m,"select",{{"row",m.occurrenceIndex(batch,0)}});run(m,"select",{{"row",m.occurrenceIndex(batch,1)},{"range",true}});
        run(m,"preview_bulk",{{"kind","category"},{"category",""}});QVERIFY(root->findChild<QObject*>("bulkDialog")->property("visible").toBool());
        run(m,"cancel_bulk");QCOMPARE(m.state().value("committed").toString(),"10.00");
        run(m,"preview_bulk",{{"kind","category"},{"category",""}});run(m,"apply_bulk",{{"preview",m.state().value("bulkPreview").toMap().value("id")}});QCOMPARE(m.state().value("committed").toString(),"10.00");
        run(m,"preview_bulk",{{"kind","remove"}});QTest::qWait(100);
        if(qEnvironmentVariableIsSet("ISPENTIT_BULK_SCREENSHOT"))QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_BULK_SCREENSHOT")));
        run(m,"apply_bulk",{{"preview",m.state().value("bulkPreview").toMap().value("id")}});const auto operation=m.state().value("bulkReceipt").toMap().value("operation");
        QCOMPARE(m.state().value("committed").toString(),"0.00");QCOMPARE(m.state().value("selectionCount").toInt(),0);
        run(m,"entry_history",{{"batch",batch},{"ordinal",0}});
        const auto history=m.state().value("history").toList();QVERIFY(!history.isEmpty());
        QCOMPARE(history.front().toMap().value("label").toString(),"Delete transactions");
        QCOMPARE(history.front().toMap().value("id"),operation);
        bool sawCategory=false;for(const auto& value:history)if(value.toMap().value("label").toString()=="Change category")sawCategory=true;QVERIFY(sawCategory);
        run(m,"preview_bulk",{{"kind","undo"},{"operation",operation}});run(m,"apply_bulk",{{"preview",m.state().value("bulkPreview").toMap().value("id")}});
        QCOMPARE(m.state().value("committed").toString(),"10.00");
        run(m,"inspect",{{"batch",batch},{"ordinal",0}});auto allocations=selected(m).value("draft").toMap().value("splits").toList();QCOMPARE(allocations.size(),2);QCOMPARE(allocations[0].toMap().value("amount").toString(),"2.00");QCOMPARE(allocations[1].toMap().value("memo").toString(),"Fare");
        run(m,"close");run(m,"open",{{"path",path}});run(m,"entry_history",{{"batch",batch},{"ordinal",0}});
        QVERIFY(m.state().value("history").toList().isEmpty());QCOMPARE(m.state().value("committed").toString(),"10.00");
    }
    void combinedSearchAndSelection() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());create(m,dir.path()+"/doc");
        const auto source=fixture(dir.path(),"D1/5/2026\nT-1.00\nPCoffee Shop\nMOriginal memo\n^\nD2/6/2026\nT-2.00\nPCoffee Other\n^\nD1/7/2026\nT3.00\nPIncome\n^\n");
        run(m,"import",{{"path",source},{"profile","DMY"}});
        run(m,"query",{{"filter","period:2026-05-01..2026-06-30 coffee"},{"projected",true}});
        QCOMPARE(m.rowCount(),2);QCOMPARE(m.state().value("withdrawals").toString(),"-3.00");
        run(m,"select",{{"row",0}});run(m,"select",{{"row",1},{"range",true}});QCOMPARE(m.state().value("selectionCount").toInt(),2);
        run(m,"select",{{"row",0},{"toggle",true}});QCOMPARE(m.state().value("selectionCount").toInt(),1);
        run(m,"query",{{"filter","regex:\"(\""},{"projected",true}},false);
        QVERIFY(m.state().value("active").toBool());QCOMPARE(m.rowCount(),2);QCOMPARE(m.state().value("withdrawals").toString(),"-3.00");
        run(m,"query",{{"filter","period:02/03/2026"},{"projected",true}},false);QVERIFY(m.state().value("active").toBool());QCOMPARE(m.rowCount(),2);
        run(m,"query",{{"filter","source: \"Original memo\""},{"projected",true}});QCOMPARE(m.rowCount(),1);
        run(m,"query",{{"filter","QIF:"},{"projected",true}});QCOMPARE(m.rowCount(),3);
        bool requested=false;auto connection=connect(&m,&ImportModel::changed,&m,[&]{if(m.canCancel()&&!requested){requested=true;m.requestCancel();}});
        run(m,"query",{{"filter","coffee"},{"projected",true}},false);disconnect(connection);QVERIFY(requested);QVERIFY(m.state().value("active").toBool());QCOMPARE(m.rowCount(),3);
        run(m,"query",{{"projected",true}});QCOMPARE(m.rowCount(),4);
        run(m,"close");create(m,dir.path()+"/second");QCOMPARE(m.state().value("selectionCount").toInt(),0);
    }
    void initTestCase() {
        if(qEnvironmentVariableIsSet("ISPENTIT_TEST_DIAGNOSTICS"))QVERIFY(ispentit::diagnostics::Collector::instance().enable());
        QCoreApplication::setOrganizationName("iSpentItTests");QCoreApplication::setApplicationName("ImportUi");
        QSettings::setDefaultFormat(QSettings::IniFormat);QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settings.path());QSettings::setPath(QSettings::IniFormat,QSettings::SystemScope,settings.path());
    }
    void init() {QSettings().clear();QSettings().setValue("datasetPath",settings.path()+"/missing.ispentit");QTest::failOnWarning(QRegularExpression(".*DelegateModel::cancel.*"));}
    void windowPositionPreference() {
        ImportModel m(storage::document_gateway());QQuickWindow window;window.resize(400,300);window.show();QTRY_VERIFY(window.isVisible());
        const auto area=window.screen()->availableGeometry();const QPoint first=area.topLeft()+QPoint(40,50);
        window.setFramePosition(first);QTRY_COMPARE(window.framePosition(),first);
        QVERIFY(!m.rememberWindowPosition());QVERIFY(m.saveWindowPosition(&window));QVERIFY(!QSettings().contains("Window/position"));
        m.setRememberWindowPosition(true);QVERIFY(m.saveWindowPosition(&window));QCOMPARE(QSettings().value("Window/position").toPoint(),first);
        // No-op saves must leave the preferences file untouched.
        QSettings preferences;preferences.sync();const auto modified=QFileInfo(preferences.fileName()).lastModified();
        QVERIFY(m.saveWindowPosition(&window));QCOMPARE(QFileInfo(preferences.fileName()).lastModified(),modified);
        const QPoint second=first+QPoint(20,20);window.setFramePosition(second);QTRY_COMPARE(window.framePosition(),second);
        QVERIFY(m.saveWindowPosition(&window));QCOMPARE(QSettings().value("Window/position").toPoint(),second);
        ImportModel reopened(storage::document_gateway());QVERIFY(reopened.rememberWindowPosition());QQuickWindow restored;restored.resize(400,300);reopened.restoreWindowPosition(&restored);restored.show();QTRY_COMPARE(restored.framePosition(),second);
        reopened.setRememberWindowPosition(false);restored.setFramePosition(first);QVERIFY(reopened.saveWindowPosition(&restored));QCOMPARE(QSettings().value("Window/position").toPoint(),second);
        restored.setFramePosition(first);reopened.restoreWindowPosition(&restored);QCOMPARE(restored.framePosition(),first);
        reopened.setRememberWindowPosition(true);QSettings().setValue("Window/position",QPoint(100000,100000));reopened.restoreWindowPosition(&restored);
        QVERIFY(restored.screen()->availableGeometry().contains(restored.framePosition()));
        QSettings().remove("Window");
    }
    void windowGeometryRestoration() {
        ImportModel m(storage::document_gateway());m.setRememberWindowPosition(true);
        QQuickWindow window;window.resize(400,300);m.restoreWindowPosition(&window);QTRY_VERIFY(window.isVisible());
        const auto area=window.screen()->availableGeometry();const QSize tall(420,std::min(600,area.height()-80));
        window.resize(tall);window.setFramePosition(area.topLeft()+QPoint(20,30));QTest::qWait(50);
        QVERIFY(m.saveWindowPosition(&window));QCOMPARE(QSettings().value("Window/size").toSize(),tall);
        QQuickWindow restored;restored.resize(200,200);m.restoreWindowPosition(&restored);QTRY_COMPARE(restored.size(),tall);
        QTRY_COMPARE(restored.framePosition(),window.framePosition());
        restored.showMaximized();QTRY_COMPARE(restored.windowState(),Qt::WindowMaximized);QTest::qWait(50);
        QVERIFY(m.saveWindowPosition(&restored));QCOMPARE(QSettings().value("Window/size").toSize(),tall);
        QQuickWindow maximized;m.restoreWindowPosition(&maximized);QTRY_COMPARE(maximized.windowState(),Qt::WindowMaximized);
        maximized.showNormal();QTRY_COMPARE(maximized.windowState(),Qt::WindowNoState);QTRY_COMPARE(maximized.size(),tall);
        QTest::qWait(50);maximized.showMinimized();QTest::qWait(50);QVERIFY(m.saveWindowPosition(&maximized));
        QQuickWindow visible;m.restoreWindowPosition(&visible);QVERIFY(visible.windowState()!=Qt::WindowMinimized);
        if(QGuiApplication::platformName()=="offscreen") {
            visible.showFullScreen();QTRY_COMPARE(visible.windowState(),Qt::WindowFullScreen);QTest::qWait(50);QVERIFY(m.saveWindowPosition(&visible));
            QQuickWindow fullScreen;m.restoreWindowPosition(&fullScreen);QTRY_COMPARE(fullScreen.windowState(),Qt::WindowFullScreen);
            fullScreen.showNormal();QTRY_COMPARE(fullScreen.size(),tall);
        }
        m.setRememberWindowPosition(false);const auto previous=QSettings().value("Window/size");visible.resize(250,250);QVERIFY(m.saveWindowPosition(&visible));QCOMPARE(QSettings().value("Window/size"),previous);
    }
    void windowPositionSettingsAndQuit() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());create(m,dir.path()+"/doc");
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        window->setProperty("currentPage","settings");auto* option=visualItem(window->contentItem(),"rememberWindowPosition");QVERIFY(option);QVERIFY(!option->property("checked").toBool());
        option->setProperty("checked",true);QVERIFY(QMetaObject::invokeMethod(option,"toggled"));QVERIFY(m.rememberWindowPosition());
        const QPoint position=window->screen()->availableGeometry().topLeft()+QPoint(15,20);window->setFramePosition(position);QTRY_COMPARE(window->framePosition(),position);
        QVERIFY(QMetaObject::invokeMethod(window,"beginQuit",Q_ARG(QVariant,QVariant(false))));QCOMPARE(QSettings().value("Window/position").toPoint(),position);QVERIFY(window->isVisible());QTRY_VERIFY(!m.busy() && !m.state().value("active").toBool());
    }
    void cachedStartupTiming() {
        QTemporaryDir dir;const auto path=dir.path()+"/doc";int count=qEnvironmentVariableIntValue("ISPENTIT_STARTUP_ROWS");if(count<=0)count=120;
        {ImportModel seed(storage::document_gateway());create(seed,path);run(seed,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        QByteArray records;for(int i=0;i<count;++i)records+="D"+QDate(2026,2,1).addDays(i).toString(Qt::ISODate).toUtf8()+"\nT-1.00\nPSynthetic "+QByteArray::number(i)+"\n^\n";
        run(seed,"import",{{"path",fixture(dir.path(),records)}});run(seed,"commit");run(seed,"close");}
        ImportModel m(storage::document_gateway((dir.path()+"/approval").toStdString()));QElapsedTimer timer;timer.start();
        run(m,"open",{{"path",path}});const auto first=timer.elapsed();QCOMPARE(m.rowCount(),count+1);QCOMPARE(m.state().value("balance").toString(),QString::number(-count)+".00");
        timer.restart();run(m,"close");const auto closing=timer.elapsed();timer.restart();run(m,"open",{{"path",path}});const auto cached=timer.elapsed();
        QCOMPARE(m.rowCount(),count+1);QCOMPARE(m.state().value("balance").toString(),QString::number(-count)+".00");QVERIFY(m.state().value("reviewReady").toBool());
        timer.restart();run(m,"review_load");const auto review=timer.elapsed();QVERIFY(m.state().value("reviewReady").toBool());QCOMPARE(m.state().value("reviewCount").toInt(),0);
        qInfo()<<"Startup synthetic rows"<<count<<"bytes"<<QFileInfo(path).size()<<"full-open-ms"<<first<<"audit-close-ms"<<closing<<"approved-open-ms"<<cached<<"deferred-review-ms"<<review;
        run(m,"close");
    }
    void visibleShutdownProgress() {
        QTemporaryDir dir;auto gateway=std::make_unique<OutcomeGateway>();gateway->delayClose=true;
        ImportModel m(std::move(gateway));create(m,dir.path()+"/doc");
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto* dialog=window->findChild<QObject*>("shutdownProgressDialog");QVERIFY(dialog);
        QVERIFY(!dialog->property("visible").toBool());
        QSignalSpy completed(&m,&ImportModel::completed);
        window->close();QVERIFY(window->isVisible());QVERIFY(m.busy());
        QVERIFY(dialog->property("visible").toBool());QVERIFY(dialog->property("modal").toBool());
        QCOMPARE(dialog->property("title").toString(),QString("Closing iSpentIt…"));
        QCOMPARE(dialog->property("standardButtons").toInt(),0);
        auto* phase=window->findChild<QObject*>("operationPhase");QVERIFY(phase);
        QTRY_COMPARE(phase->property("text").toString(),QString("Checking file"));
        QVERIFY(window->isVisible());QVERIFY(m.busy());
        auto* indicator=window->findChild<QObject*>("activityIndicator");QVERIFY(indicator);
        QVERIFY(indicator->property("running").toBool());QVERIFY(indicator->property("visible").toBool());
        QVERIFY(!window->findChild<QObject*>("importStatement")->property("enabled").toBool());
        QCOMPARE(window->findChild<QObject*>("shutdownProgressMessage")->property("text").toString(),phase->property("text").toString());
        auto* spinner=window->findChild<QQuickItem*>("shutdownActivityIndicator");QVERIFY(spinner);
        QVERIFY(spinner->property("running").toBool());QVERIFY(spinner->isVisible());
        QTest::keyClick(window,Qt::Key_Escape);
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,QPoint(8,8));
        QVERIFY(dialog->property("visible").toBool());
        if(QGuiApplication::platformName()!=QStringLiteral("offscreen")) {
            QTest::qWait(100);
            const auto frame=[&]{const auto image=window->grabWindow();const auto scale=image.devicePixelRatio();const auto pos=spinner->mapToScene(QPointF());return image.copy(QRectF(pos.x()*scale,pos.y()*scale,spinner->width()*scale,spinner->height()*scale).toAlignedRect());};
            const auto first=frame();QVERIFY(!first.isNull());QTest::qWait(150);
            QVERIFY(first!=frame());
        }
        window->close();QVERIFY(window->isVisible());QCOMPARE(completed.count(),0);
        QTRY_VERIFY(!m.busy());QTRY_VERIFY(!window->isVisible());QCOMPARE(completed.count(),1);
        QVERIFY(!m.state().value("active").toBool());
    }
    void cachedStartupReviewAndQuit() {
        QTemporaryDir dir;const auto path=dir.path()+"/doc";
        ImportModel m(storage::document_gateway((dir.path()+"/approval").toStdString()));
        create(m,path);run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT-10\nPA\n^\n")}});run(m,"commit");
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT-10\nPB\n^\n")}});
        QCOMPARE(m.state().value("reviewCount").toInt(),1);run(m,"close");run(m,"open",{{"path",path}});
        QVERIFY(m.state().value("reviewReady").toBool());QCOMPARE(m.state().value("balance").toString(),"-20.00");
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        QVERIFY(QMetaObject::invokeMethod(window,"requestCommit"));QTRY_VERIFY(!m.busy() && m.state().value("reviewReady").toBool());
        QTRY_VERIFY(window->findChild<QObject*>("acceptanceDialog")->property("visible").toBool());QVERIFY(QMetaObject::invokeMethod(window->findChild<QObject*>("acceptanceDialog"),"close"));QCOMPARE(m.state().value("reviewCount").toInt(),1);QCOMPARE(m.state().value("newTransactions").toInt(),1);
        run(m,"close");run(m,"open",{{"path",path}});QVERIFY(m.state().value("reviewReady").toBool());
        auto* review=visualItem(window->contentItem(),"reviewNavigation");QVERIFY(review);QVERIFY(QMetaObject::invokeMethod(review,"clicked"));QTRY_VERIFY(!m.busy() && m.state().value("reviewReady").toBool());QCOMPARE(m.state().value("reviewCount").toInt(),1);
        QVERIFY(QMetaObject::invokeMethod(window,"beginQuit",Q_ARG(QVariant,QVariant(false))));QVERIFY(window->isVisible());
        QVERIFY(m.busy());QVERIFY(window->findChild<QObject*>("activityIndicator")->property("running").toBool());
        QCOMPARE(window->findChild<QObject*>("operationPhase")->property("text").toString(),QString("Closing file…"));
        window->close();QVERIFY(window->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy() && !m.state().value("active").toBool(),30000);
        QVERIFY(QDir(dir.path()+"/approval").entryList({"*.verified"},QDir::Files).isEmpty());
    }
    void closingApprovalFailure() {
        QTemporaryDir dir;const auto cache=dir.path()+"/blocked";QFile file(cache);QVERIFY(file.open(QIODevice::WriteOnly));file.write("occupied");file.close();
        auto gateway=std::make_unique<OutcomeGateway>();gateway->failClose=true;ImportModel m(std::move(gateway));create(m,dir.path()+"/doc");
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        QVERIFY(QMetaObject::invokeMethod(window,"beginQuit",Q_ARG(QVariant,QVariant(false))));QVERIFY(window->isVisible());
        QVERIFY(m.busy());QVERIFY(window->findChild<QObject*>("activityIndicator")->property("running").toBool());
        QCOMPARE(window->findChild<QObject*>("operationPhase")->property("text").toString(),QString("Closing file…"));
        window->close();QVERIFY(window->isVisible());
        QTRY_VERIFY(!m.busy());QVERIFY(!m.error().isEmpty());QVERIFY(m.state().value("active").toBool());QVERIFY(window->isVisible());
        QTRY_VERIFY(!window->findChild<QObject*>("shutdownProgressDialog")->property("visible").toBool());
        QVERIFY(window->findChild<QObject*>("closeAuditFailure")->property("visible").toBool());
        auto* quit=window->findChild<QObject*>("closeAuditQuitAnyway");QVERIFY(quit);
        QVERIFY(QMetaObject::invokeMethod(quit,"clicked"));QVERIFY(window->isVisible());QVERIFY(m.busy());
        QVERIFY(window->findChild<QObject*>("shutdownProgressDialog")->property("visible").toBool());
        QTRY_VERIFY(!m.busy() && !m.state().value("active").toBool());QTRY_VERIFY(!window->isVisible());
    }
    void storeConsent_data() {
        QTest::addColumn<QString>("action");
        for (const auto* action : {"quit", "close", "escape", "agree", "writeFailure"})
            QTest::newRow(action) << QString(action);
    }
    void storeConsent() {
        QFETCH(QString, action);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto remembered = dir.filePath("Remembered Ledger.ispentit");
        const auto launched = dir.filePath("Explorer Ledger.spentit");
        if (action == "agree") {
            ImportModel owner(storage::document_gateway());
            create(owner, launched);
            run(owner, "close");
        }
        QSettings().setValue("datasetPath", remembered);
        const auto key = QStringLiteral("MicrosoftStore/financialDataConsent");
        const auto file = dir.filePath("consent.ini");
        QSettings preferences(file, QSettings::IniFormat);
        QCOMPARE(requestStoreConsent(preferences, true), StoreConsent::packageChecked);
        QVERIFY(!preferences.contains(key));
        if (action == "writeFailure") {
            // A directory at the settings filename prevents a durable save.
            QVERIFY(QDir().mkdir(file));
        } else if (action == "agree") {
            preferences.setValue(key, "unknown-revision");
        }
        const bool quitOnClose = QGuiApplication::quitOnLastWindowClosed();
        bool shown = false;
        QTimer drive;
        drive.setSingleShot(true);
        connect(&drive, &QTimer::timeout, &drive, [&] {
            for (auto* top : QGuiApplication::topLevelWindows()) {
                if (top->objectName() != "storeConsent" || !top->isVisible()) continue;
                auto* w = qobject_cast<QQuickWindow*>(top);
                QVERIFY(w);
                const auto cleanup = qScopeGuard([w] { if (w->isVisible()) w->close(); });
                shown = true;
                QVERIFY(QTest::qWaitForWindowExposed(w));
                auto* read = visualItem(w->contentItem(), "readPrivacy");
                auto* agree = visualItem(w->contentItem(), "consentAgree");
                auto* quit = visualItem(w->contentItem(), "consentQuit");
                QVERIFY(read && agree && quit);
                QVERIFY(!agree->hasActiveFocus());
                const auto capture = qEnvironmentVariable("ISPENTIT_CONSENT_CAPTURE");
                if (!capture.isEmpty()) {
                    QTest::qWait(100);
                    QVERIFY(w->grabWindow().save(capture + ".png"));
                }
                read->forceActiveFocus();
                QTest::keyClick(w, Qt::Key_Space);
                QVERIFY(!agree->isVisible());
                auto* policy = visualItem(w->contentItem(), "consentPolicyText");
                QVERIFY(policy && policy->isVisible() && policy->property("readOnly").toBool());
                QVERIFY(policy->property("text").toString().contains("this policy. Ever."));
                QVERIFY(!preferences.contains(key) || action == "agree");
                auto* back = visualItem(w->contentItem(), "consentBack");
                QVERIFY(back);
                if (action == "escape") {
                    QVERIFY(policy->hasActiveFocus());
                    QTest::keyClick(w, Qt::Key_Escape);
                }
                else QVERIFY(QMetaObject::invokeMethod(back, "clicked"));
                QVERIFY(agree->isVisible());
                QVERIFY(read->hasActiveFocus());
                w->resize(w->minimumSize());
                QTest::qWait(50);
                QVERIFY(agree->width() >= agree->implicitWidth());
                QVERIFY(agree->mapToScene(QPointF(agree->width(), agree->height())).y() <= w->height());
                if (action == "close") w->close();
                else if (action == "escape") QTest::keyClick(w, Qt::Key_Escape);
                else QVERIFY(QMetaObject::invokeMethod(action == "quit" ? quit : agree, "clicked"));
                QVERIFY(!w->isVisible());
                return;
            }
        });
        drive.start(50);
        const auto result = requestStoreConsent(preferences);
        QVERIFY(shown);
        QCOMPARE(QGuiApplication::quitOnLastWindowClosed(), quitOnClose);
        QCOMPARE(QSettings().value("datasetPath").toString(), remembered);
        QVERIFY(!QFileInfo::exists(remembered));
        if (action == "writeFailure") {
            QCOMPARE(result, StoreConsent::saveFailed);
        } else if (action == "agree") {
            QCOMPARE(result, StoreConsent::granted);
            QSettings next(file, QSettings::IniFormat);
            shown = false;
            drive.start(50);
            QCOMPARE(requestStoreConsent(next), StoreConsent::granted);
            QVERIFY(!shown);
            drive.stop();
            ImportModel model(storage::document_gateway());
            model.setLaunchDocument(launched);
            QSignalSpy commands(&model, &ImportModel::completed);
            QQmlApplicationEngine engine;
            engine.rootContext()->setContextProperty("workflow", &model);
            engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
            QVERIFY(!engine.rootObjects().isEmpty());
            QTRY_VERIFY(!model.busy() && model.state().value("active").toBool());
            QCOMPARE(commands.size(), 1);
            QCOMPARE(commands.first().first().toString(), QString("open"));
            QCOMPARE(model.state().value("path").toString(), launched);
            run(model, "close");
        } else {
            QCOMPARE(result, StoreConsent::declined);
            QVERIFY(!preferences.contains(key));
        }
    }
    void startupDataset_data() {
        QTest::addColumn<QString>("kind");
        for(const auto* kind:{"public","protected","missing","invalid","locked"})QTest::newRow(kind)<<QString(kind);
    }
    void startupDataset() {
        QFETCH(QString,kind);
        QTemporaryDir dir;const auto path=dir.path()+"/startup.ispentit";
        ImportModel owner(storage::document_gateway());
        if(kind=="public" || kind=="protected" || kind=="locked") {
            run(owner,"create",{{"path",path},{"name","Startup test"},{"currency","CAD"},{"protected",kind=="protected"},{"password","synthetic"},{"confirmation","synthetic"}});
            if(kind!="locked")run(owner,"close");
        } else if(kind=="invalid") {
            QFile file(path);QVERIFY(file.open(QIODevice::WriteOnly));file.write("not a dataset");file.close();
        }
        QSettings().setValue("datasetPath",path);
        ImportModel m(storage::document_gateway());
        QSignalSpy startupCommands(&m,&ImportModel::completed);
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        auto* close=root->findChild<QObject*>("fileCloseDataset");QVERIFY(close);
        QTRY_VERIFY(!root->property("startupPending").toBool());QTRY_VERIFY(!m.busy());
        QCOMPARE(startupCommands.size(),1);
        QCOMPARE(startupCommands.front()[0].toString(),QString("open"));
        if(kind!="public") {
            QVERIFY(!m.state().value("active").toBool());QVERIFY(!close->property("enabled").toBool());
            QVERIFY(root->findChild<QObject*>("welcomeScreen")->property("visible").toBool());
            if(kind=="protected") {QVERIFY(m.state().value("unlockRequired").toBool());QVERIFY(m.error().isEmpty());}
            else QVERIFY(!m.error().isEmpty() || m.state().value("unlockRequired").toBool());
            return;
        }
        QVERIFY2(m.state().value("active").toBool(),qPrintable(m.error()));
        QVERIFY(!root->findChild<QObject*>("welcomeScreen")->property("visible").toBool());
        root->setProperty("dirty",true);QVERIFY(QMetaObject::invokeMethod(close,"triggered"));
        QTRY_VERIFY(root->findChild<QObject*>("unsavedDialog")->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("guardStay"),"clicked"));QVERIFY(m.state().value("active").toBool());
        QVERIFY(QMetaObject::invokeMethod(close,"triggered"));
        QSignalSpy lifecycle(&m,&ImportModel::completed);
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("guardDiscard"),"clicked"));
        QTRY_VERIFY(!m.state().value("active").toBool());
        // Closing schedules a probe. Its retained canOpen flag is not a new
        // completion, and a fixed sleep can click Open while that probe is busy.
        const auto probed=[&]{for(const auto& event:lifecycle)if(event[0].toString()=="probe")return true;return false;};
        QTRY_VERIFY_WITH_TIMEOUT(probed(),30000);
        if(m.diagnosticsEnabled()) {
            const auto observed=diagnostics::Collector::instance().snapshot();
            QCOMPARE(observed.latest.action,diagnostics::Action::probe);
            QVERIFY(observed.latest.delivered!=0);
        }
        QVERIFY(m.state().value("canOpen").toBool());QVERIFY(!m.state().value("active").toBool());
        QVERIFY(root->findChild<QObject*>("welcomeScreen")->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("openPublicDataset"),"clicked"));
        QTRY_VERIFY(m.state().value("active").toBool());
    }

    void browseDataset_data() {
        QTest::addColumn<QString>("kind");
        for(const auto* kind:{"public","protected","locked"})QTest::newRow(kind)<<QString(kind);
    }
    void browseDataset() {
        QFETCH(QString,kind);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path=dir.filePath("selected file.ispentit");
        const auto remembered=QSettings().value("datasetPath");
        ImportModel owner(storage::document_gateway());
        run(owner,"create",{{"path",path},{"name","Picked file"},{"currency","CAD"},{"protected",kind=="protected"},{"password","synthetic"},{"confirmation","synthetic"}});
        if(kind!="locked")run(owner,"close");
        QSettings().setValue("datasetPath",remembered);

        ImportModel model(storage::document_gateway());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("workflow",&model);
        engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
        QVERIFY(window);
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(!model.busy() && !window->property("startupPending").toBool());
        auto* browse=window->findChild<QObject*>("browseDataset");
        auto* picker=window->findChild<QObject*>("openDatasetDialog");
        auto* location=window->findChild<QObject*>("datasetPath");
        QVERIFY(browse && picker && location);
        QVERIFY(picker->setProperty("options",8)); // QFileDialogOptions::DontUseNativeDialog
        QVERIFY(picker->setProperty("popupType",0)); // Popup.Item keeps focus in the offscreen test window.
        QSignalSpy commands(&model,&ImportModel::completed);

        QVERIFY(QMetaObject::invokeMethod(browse,"clicked"));
        QTRY_VERIFY(picker->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(picker,"reject"));
        QTRY_VERIFY(!picker->property("visible").toBool());
        QCOMPARE(location->property("text"),remembered);
        QVERIFY(commands.isEmpty());

        QVERIFY(QMetaObject::invokeMethod(location,"textEdited"));
        QVERIFY(QMetaObject::invokeMethod(browse,"clicked"));
        QTRY_VERIFY(picker->property("visible").toBool());
        auto* dialog=window->findChild<QObject*>("fileNameTextField");
        while(dialog && !dialog->inherits("QQuickFileDialogImpl"))dialog=dialog->parent();
        QVERIFY(dialog);
        QVERIFY(dialog->setProperty("currentFolder",QUrl::fromLocalFile(dir.path())));
        QVERIFY(dialog->setProperty("selectedFile",QUrl::fromLocalFile(path)));
        QVERIFY(QMetaObject::invokeMethod(dialog,"accept"));
        QTRY_VERIFY_WITH_TIMEOUT(!commands.isEmpty() && !model.busy(),30000);
        QCOMPARE(commands.size(),1);
        QCOMPARE(commands.first().at(0).toString(),QString("open"));
        QCOMPARE(location->property("text").toString(),path);
        QCOMPARE(model.state().value("path").toString(),path);

        if(kind=="locked") {
            QVERIFY(!commands.first().at(1).toBool());
            QVERIFY(!model.state().value("active").toBool());
            QVERIFY(!model.error().isEmpty());
            QCOMPARE(QSettings().value("datasetPath"),remembered);
            run(owner,"close");
            return;
        }
        if(kind=="protected") {
            QVERIFY(commands.first().at(1).toBool());
            QVERIFY(!model.state().value("active").toBool());
            QVERIFY(model.state().value("unlockRequired").toBool());
            QVERIFY(model.error().isEmpty());
            QCOMPARE(QSettings().value("datasetPath"),remembered);
            auto* password=window->findChild<QQuickItem*>("unlockPassword");
            QVERIFY(password);
            QTRY_VERIFY(password->hasActiveFocus());
            password->setProperty("text","synthetic");
            QTest::keyClick(window,Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(model.state().value("active").toBool() && !model.busy(),30000);
            QCOMPARE(commands.size(),2);
            QCOMPARE(commands.last().at(0).toString(),QString("unlock"));
        }
        QVERIFY2(model.state().value("active").toBool(),qPrintable(model.error()));
        QCOMPARE(model.state().value("name").toString(),QString("Picked file"));
        QCOMPARE(QSettings().value("datasetPath").toString(),path);
        run(model,"close");
    }

    void launchDocumentArgument() {
        QString error;
        QCOMPARE(ImportModel::launchDocumentPath({"iSpentIt.exe","--smoke-create"},&error),QString());
        QVERIFY(error.isEmpty());
        QCOMPARE(ImportModel::launchDocumentPath({"iSpentIt.exe","Household.spentit"},&error),QFileInfo("Household.spentit").absoluteFilePath());
        QCOMPARE(ImportModel::launchDocumentPath({"iSpentIt.exe","--diagnostics","Household.ispentit"},&error),QFileInfo("Household.ispentit").absoluteFilePath());
        QVERIFY(error.isEmpty());
        QVERIFY(ImportModel::launchDocumentPath({"iSpentIt.exe","a.ispentit","b.ispentit"},&error).isEmpty());
        QCOMPARE(error,QString("Open one iSpentIt file at a time."));
        error.clear();
        QVERIFY(ImportModel::launchDocumentPath({"iSpentIt.exe","--not-a-command"},&error).isEmpty());
        QCOMPARE(error,QString("iSpentIt does not recognize that command."));
        error.clear();
        QVERIFY(ImportModel::launchDocumentPath({"iSpentIt.exe","Statement.qif"},&error).isEmpty());
        QVERIFY(error.isEmpty());
        QCOMPARE(ImportModel::launchStatementPath({"iSpentIt.exe","Statement.QIF"},&error),QFileInfo("Statement.QIF").absoluteFilePath());
        QVERIFY(error.isEmpty());
        QCOMPARE(ImportModel::launchStatementPath({"iSpentIt.exe","card.ofx"},&error),QFileInfo("card.ofx").absoluteFilePath());
        QCOMPARE(ImportModel::launchDocumentPath({"iSpentIt.exe","notes.txt"},&error),QFileInfo("notes.txt").absoluteFilePath());
        QVERIFY(ImportModel::launchStatementPath({"iSpentIt.exe","exchange.ispentit.json"},&error).isEmpty());
        QVERIFY(ImportModel::launchDocumentPath({"iSpentIt.exe","a.qif","b.ofx"},&error).isEmpty());
        QCOMPARE(error,QString("iSpentIt imports one statement at a time."));
        error.clear();
        QVERIFY(ImportModel::launchStatementPath({"iSpentIt.exe","Household.ispentit","card.qif"},&error).isEmpty());
        QCOMPARE(error,QString("iSpentIt imports one statement at a time."));
    }
    void statementFileOpen() {
        QTemporaryDir dir;
        const auto ispentit=QFileInfo(dir.path()+"/household.ispentit").absoluteFilePath();
        const auto statement=QFileInfo(dir.path()+"/january.qif").absoluteFilePath();
        const auto second=QFileInfo(dir.path()+"/february.qif").absoluteFilePath();
        const auto other=QFileInfo(dir.path()+"/notes.ispentit.json").absoluteFilePath();
        QFile source(statement);
        QVERIFY(source.open(QIODevice::WriteOnly));
        source.write("D15/01/2026\nT-3.50\nPDropped\n^\n");
        source.close();
        QFile again(second);
        QVERIFY(again.open(QIODevice::WriteOnly));
        again.write("D16/01/2026\nT-4.00\nPOther\n^\n");
        again.close();
        ImportModel cold(storage::document_gateway());
        QCOMPARE(cold.launchFileKind(statement),QString("statement"));
        QCOMPARE(cold.launchFileKind("Household.SPENTIT"),QString("document"));
        QCOMPARE(cold.datasetFilename("Household.spentit"),QString("Household.spentit"));
        QCOMPARE(cold.launchFileKind(ispentit),QString("document"));
        QCOMPARE(cold.launchFileKind(other),QString("other"));
        QCOMPARE(cold.launchFileKind("Card.OFX"),QString("statement"));
        const auto remembered=cold.state().value("path").toString();
        QCOMPARE(int(cold.deliverLaunchStatement(statement)),int(ImportModel::LaunchDelivery::open));
        QCOMPARE(cold.pendingStatement(),statement);
        QCOMPARE(cold.pendingStatementName(),QString("january.qif"));
        QCOMPARE(cold.state().value("path").toString(),remembered);
        QCOMPARE(int(cold.deliverLaunchStatement(statement)),int(ImportModel::LaunchDelivery::attention));
        QCOMPARE(cold.statementNotice(),QString());
        QSignalSpy refused(&cold,&ImportModel::statementNoticeChanged);
        QCOMPARE(int(cold.deliverLaunchStatement(second)),int(ImportModel::LaunchDelivery::attention));
        QCOMPARE(cold.pendingStatement(),statement);
        QCOMPARE(cold.statementNotice(),QString("iSpentIt imports one statement at a time."));
        QVERIFY(refused.count()>0);
        ImportModel openFile(storage::document_gateway());
        create(openFile,ispentit);
        const auto first=openFile.state().value("accountId").toString();
        const auto firstName=openFile.state().value("name").toString();
        const auto savings=openFile.state().value("nextAccountId").toString();
        run(openFile,"create_account",{{"id",savings},{"name","Savings"},{"currency","CAD"},{"date","2026-01-01"}});
        QCOMPARE(openFile.state().value("accountId").toString(),savings);
        run(openFile,"archive_account",{{"operation",openFile.newIdentity()}});
        const auto archived=openFile.state().value("archivedAccounts").toList();
        QVERIFY2(!archived.isEmpty(), qPrintable(openFile.state().value("name").toString()));
        QCOMPARE(archived.front().toMap().value("id").toString(), savings);
        QCOMPARE(int(openFile.deliverLaunchDocument(dir.path()+"/other.ispentit")),int(ImportModel::LaunchDelivery::attention));
        QCOMPARE(openFile.state().value("path").toString(),ispentit);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("workflow",&openFile);
        engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto* root=engine.rootObjects().first();
        auto invoke=[&](const QVariantList& files,const QString& account){
            return QMetaObject::invokeMethod(root,"requestExternalFiles",Q_ARG(QVariant,QVariant(files)),Q_ARG(QVariant,QVariant(account)));
        };
        auto* quick=qobject_cast<QQuickWindow*>(root);
        QVERIFY(quick && quick->contentItem());
        auto find=[&](const QString& name){return visualItem(quick->contentItem(),name);};
        QTRY_VERIFY(find("ledgerStatementDrop"));
        QVERIFY(find("ledgerStatementDrop")->property("visible").toBool());
        QTRY_VERIFY(find("accountStatementDrop_"+savings));
        auto* archivedDrop=find("accountStatementDrop_"+savings);
        QCOMPARE(archivedDrop->property("statementAccount").toString(),savings);
        QVERIFY(find("accountStatementDrop_"+first));
        QVERIFY(QMetaObject::invokeMethod(find("reportsNavigation"),"clicked"));
        QTRY_VERIFY(!find("ledgerStatementDrop")->property("visible").toBool());
        QCOMPARE(root->property("ledgerStatementAccount").toString(),QString());
        QTRY_VERIFY_WITH_TIMEOUT(!openFile.busy(),30000);
        QVERIFY(invoke(QVariantList{other},QString()));
        QCOMPARE(openFile.statementNotice(),QString("iSpentIt imports QIF, OFX, QFX, QBO, and ASO statements."));
        QCOMPARE(root->property("workspaceFeedback").toString(),openFile.statementNotice());
        QVERIFY(invoke(QVariantList{statement,second},first));
        QCOMPARE(openFile.statementNotice(),QString("iSpentIt imports one statement at a time."));
        QVERIFY(invoke(QVariantList{QUrl::fromLocalFile(statement)},savings));
        QCOMPARE(openFile.statementNotice(),QString("This account is archived. Reactivate it before importing."));
        QVERIFY(!openFile.state().value("importDestination").toBool());
        QVERIFY(invoke(QVariantList{statement},first));
        QTRY_VERIFY_WITH_TIMEOUT(!openFile.busy(),30000);
        QVERIFY2(openFile.error().isEmpty(),qPrintable(openFile.error()));
        QCOMPARE(openFile.state().value("accountId").toString(),first);
        QCOMPARE(openFile.state().value("name").toString(),firstName);
        QCOMPARE(selected(openFile).value("draft").toMap().value("payee").toString(),QString("Dropped"));
        QVERIFY(invoke(QVariantList{second},QString()));
        QTRY_VERIFY_WITH_TIMEOUT(!openFile.busy(),30000);
        QTRY_VERIFY(root->findChild<QObject*>("importDestinationDialog")->property("visible").toBool());
        run(openFile,"cancel_import_destination");
        QTRY_VERIFY(!root->findChild<QObject*>("importDestinationDialog")->property("visible").toBool());
        QSignalSpy delivered(&openFile,&ImportModel::externalStatement);
        QCOMPARE(int(openFile.deliverLaunchStatement(second)),int(ImportModel::LaunchDelivery::open));
        QCOMPARE(delivered.count(),1);
        QTRY_VERIFY_WITH_TIMEOUT(root->findChild<QObject*>("importDestinationDialog")->property("visible").toBool(),30000);
        run(openFile,"cancel_import_destination");
        ImportModel waiting(storage::document_gateway());
        QCOMPARE(int(waiting.deliverLaunchStatement(statement)),int(ImportModel::LaunchDelivery::open));
        QQmlApplicationEngine welcome;
        welcome.rootContext()->setContextProperty("workflow",&waiting);
        welcome.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!welcome.rootObjects().isEmpty());
        auto* welcomeRoot=welcome.rootObjects().first();
        QTRY_VERIFY(welcomeRoot->findChild<QObject*>("welcomeScreen")->property("visible").toBool());
        auto* notice=welcomeRoot->findChild<QObject*>("pendingStatementNotice");
        QVERIFY(notice);
        QTRY_VERIFY(notice->property("visible").toBool());
        QCOMPARE(notice->property("text").toString(),QString("Open or create a file. iSpentIt will then import january.qif."));
        const auto created=QFileInfo(dir.path()+"/created.ispentit").absoluteFilePath();
        create(waiting,created);
        QTRY_VERIFY_WITH_TIMEOUT(!waiting.busy(),30000);
        QVERIFY(welcomeRoot->findChild<QObject*>("importDestinationDialog")->property("visible").toBool());
        QCOMPARE(waiting.state().value("path").toString(),created);
    }
    void launchDocument_data() {
        QTest::addColumn<QString>("kind");
        for(const auto* kind:{"public","protected","missing"})QTest::newRow(kind)<<QString(kind);
    }
    void launchDocument() {
        QFETCH(QString,kind);
        QTemporaryDir dir;
        const auto remembered=dir.path()+"/remembered.ispentit";
        const auto launched=dir.path()+"/launched.ispentit";
        ImportModel owner(storage::document_gateway());
        run(owner,"create",{{"path",remembered},{"name","Remembered"},{"currency","CAD"},{"protected",false}});
        run(owner,"close");
        if(kind!="missing") {
            run(owner,"create",{{"path",launched},{"name","Launched"},{"currency","CAD"},{"protected",kind=="protected"},{"password","synthetic"},{"confirmation","synthetic"}});
            run(owner,"close");
        }
        QSettings().setValue("datasetPath",remembered);
        ImportModel m(storage::document_gateway());
        QString error;
        const auto requested=ImportModel::launchDocumentPath({"iSpentIt.exe",launched},&error);
        QVERIFY(error.isEmpty());
        m.setLaunchDocument(requested);
        QCOMPARE(m.state().value("path").toString(),QFileInfo(launched).absoluteFilePath());
        QVERIFY(m.state().value("startup").toBool());
        QSignalSpy startupCommands(&m,&ImportModel::completed);
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        QTRY_VERIFY(!root->property("startupPending").toBool());QTRY_VERIFY(!m.busy());
        QCOMPARE(startupCommands.size(),1);
        QCOMPARE(startupCommands.front()[0].toString(),QString("open"));
        QCOMPARE(m.state().value("path").toString(),QFileInfo(launched).absoluteFilePath());
        if(kind=="public") {
            QVERIFY2(m.state().value("active").toBool(),qPrintable(m.error()));
            const auto accounts=m.state().value("accounts").toList();
            QVERIFY(!accounts.isEmpty());
            QCOMPARE(accounts.front().toMap().value("name").toString(),QString("Launched"));
            QCOMPARE(QSettings().value("datasetPath").toString(),QFileInfo(launched).absoluteFilePath());
            return;
        }
        QVERIFY(!m.state().value("active").toBool());
        QCOMPARE(QSettings().value("datasetPath").toString(),remembered);
        QVERIFY(root->findChild<QObject*>("welcomeScreen")->property("visible").toBool());
        if(kind=="protected") {QVERIFY(m.state().value("unlockRequired").toBool());QVERIFY(m.error().isEmpty());}
        else QVERIFY(!m.error().isEmpty());
    }

    void externalDocumentChoice() {
        QTemporaryDir dir;
        const auto first=QFileInfo(dir.path()+"/first.ispentit").absoluteFilePath();
        const auto second=QFileInfo(dir.path()+"/second.ispentit").absoluteFilePath();
        ImportModel m(storage::document_gateway());
        QCOMPARE(int(m.deliverLaunchDocument(first)),int(ImportModel::LaunchDelivery::open));
        QCOMPARE(m.state().value("path").toString(),first);
        QVERIFY(m.state().value("startup").toBool());
        QCOMPARE(int(m.deliverLaunchDocument(second)),int(ImportModel::LaunchDelivery::attention));
        QCOMPARE(int(m.deliverLaunchDocument(QString())),int(ImportModel::LaunchDelivery::ignored));
        QCOMPARE(m.state().value("path").toString(),first);
        run(m,"probe",{{"path",first}},false);
        QCOMPARE(int(m.deliverLaunchDocument(second)),int(ImportModel::LaunchDelivery::open));
        QCOMPARE(m.state().value("path").toString(),second);
        run(m,"create",{{"path",second},{"name","Second"},{"currency","CAD"},{"protected",false}});
        QVERIFY(m.state().value("active").toBool());
        QCOMPARE(int(m.deliverLaunchDocument(first)),int(ImportModel::LaunchDelivery::attention));
        QCOMPARE(m.state().value("path").toString(),second);
        QCOMPARE(m.state().value("accounts").toList().front().toMap().value("name").toString(),QString("Second"));
    }
    void externalDocument_data() {
        QTest::addColumn<QString>("kind");
        for(const auto* kind:{"public","protected","missing"})QTest::newRow(kind)<<QString(kind);
    }
    void externalDocument() {
        QFETCH(QString,kind);
        QTemporaryDir dir;
        const auto remembered=dir.path()+"/remembered.ispentit";
        const auto launched=dir.path()+"/launched.ispentit";
        ImportModel owner(storage::document_gateway());
        run(owner,"create",{{"path",remembered},{"name","Remembered"},{"currency","CAD"},{"protected",false}});
        run(owner,"close");
        if(kind!="missing") {
            run(owner,"create",{{"path",launched},{"name","Launched"},{"currency","CAD"},{"protected",kind=="protected"},{"password","synthetic"},{"confirmation","synthetic"}});
            run(owner,"close");
        }
        QSettings().setValue("datasetPath",remembered);
        ImportModel m(storage::document_gateway());
        m.holdLaunch();
        QSignalSpy startupCommands(&m,&ImportModel::completed);
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        QVERIFY(m.launchHeld());
        QTest::qWait(100);
        QVERIFY(m.launchHeld());QVERIFY(!m.busy());QVERIFY(!m.state().value("active").toBool());
        QCOMPARE(startupCommands.size(),0);
        QVERIFY(!root->findChild<QObject*>("welcomeScreen")->property("visible").toBool());
        QCOMPARE(int(m.deliverLaunchDocument(launched)),int(ImportModel::LaunchDelivery::open));
        QVERIFY(!m.launchHeld());
        QTRY_VERIFY(!root->property("startupPending").toBool());QTRY_VERIFY(!m.busy());
        QCOMPARE(startupCommands.size(),1);
        QCOMPARE(startupCommands.front()[0].toString(),QString("open"));
        QCOMPARE(m.state().value("path").toString(),QFileInfo(launched).absoluteFilePath());
        if(kind=="public") {
            QVERIFY2(m.state().value("active").toBool(),qPrintable(m.error()));
            const auto accounts=m.state().value("accounts").toList();
            QVERIFY(!accounts.isEmpty());
            QCOMPARE(accounts.front().toMap().value("name").toString(),QString("Launched"));
            QCOMPARE(QSettings().value("datasetPath").toString(),QFileInfo(launched).absoluteFilePath());
            QCOMPARE(int(m.deliverLaunchDocument(remembered)),int(ImportModel::LaunchDelivery::attention));
            QVERIFY(m.state().value("active").toBool());
            QCOMPARE(m.state().value("accounts").toList().front().toMap().value("name").toString(),QString("Launched"));
            return;
        }
        QVERIFY(!m.state().value("active").toBool());
        QCOMPARE(QSettings().value("datasetPath").toString(),remembered);
        QVERIFY(root->findChild<QObject*>("welcomeScreen")->property("visible").toBool());
        if(kind=="protected") {QVERIFY(m.state().value("unlockRequired").toBool());QVERIFY(m.error().isEmpty());}
        else QVERIFY(!m.error().isEmpty());
    }

    void configuredDatesAndCategories() {
        QTemporaryDir dir;const auto path=dir.path()+"/dates.ispentit";
        ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("workflow",&m);
        engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto* root=engine.rootObjects().first();
        run(m,"create",{{"path",path},{"name","Dates"},{"currency","CAD"},{"protected",false},{"dateFormat","DD/MM/YYYY"},{"defaultCategories",true}});
        QCOMPARE(m.state().value("dateFormat").toString(),QString("DD/MM/YYYY"));QCOMPARE(m.state().value("categories").toList().size(),60);
        run(m,"opening",{{"date","28/09/2026"},{"amount","0.00"}});
        QCOMPARE(m.state().value("openingDate").toString(),QString("28/09/2026"));
        QFile source(dir.path()+"/dates.qif");QVERIFY(source.open(QIODevice::WriteOnly));source.write("D10/11/2026\nT-1.00\nPSynthetic date\n^\n");source.close();
        run(m,"import",{{"path",source.fileName()},{"profile","MDY"}});
        auto selected=m.state().value("selected").toMap();auto draft=selected.value("draft").toMap();QCOMPARE(draft.value("date").toString(),QString("11/10/2026"));
        draft["date"]="29/02/2026";run(m,"save",draft,false);QVERIFY(!m.error().isEmpty());
        draft["date"]="12/10/2026";run(m,"save",draft);run(m,"commit");
        run(m,"correct_opening",{{"date","29/09/2026"},{"amount","1.00"}});
        run(m,"undo_action",m.state().value("actionUndo").toMap());
        QVERIFY(m.state().value("canRedoAction").toBool());
        auto* search=root->findChild<QObject*>("ledgerSearch");
        QVERIFY(search);
        QVERIFY(search->setProperty("text","period:11/10/2026..12/10/2026 \"Synthetic date\""));
        QVERIFY(QMetaObject::invokeMethod(search,"accepted"));
        QTRY_VERIFY(!m.busy());
        QCOMPARE(m.rowCount(),1);
        QCOMPARE(m.rowRecord(0).value("date").toString(),QString("12/10/2026"));
        const auto undoId=m.state().value("actionUndo").toMap().value("id");
        QVERIFY(!undoId.toString().isEmpty());

        auto* settings=root->findChild<QObject*>("sidebarSettings");
        QVERIFY(settings && QMetaObject::invokeMethod(settings,"clicked"));
        QCOMPARE(root->property("currentPage").toString(),QString("settings"));
        auto* format=root->findChild<QObject*>("fileDateFormat");
        auto* custom=root->findChild<QObject*>("fileCustomDateFormat");
        auto* save=root->findChild<QObject*>("saveDateFormat");
        QVERIFY(format && custom && save);
        QCOMPARE(format->property("currentText").toString(),QString("DD/MM/YYYY"));
        QVERIFY(!save->property("enabled").toBool());
        QVERIFY(format->setProperty("currentIndex",5));
        QVERIFY(QMetaObject::invokeMethod(format,"activated",Q_ARG(int,5)));
        QVERIFY(save->property("enabled").toBool());
        QVERIFY(QMetaObject::invokeMethod(save,"clicked"));
        QTRY_VERIFY(!m.busy());
        QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("dateFormat").toString(),QString("MM/DD/YYYY"));
        QCOMPARE(search->property("text").toString(),QString("period:10/11/2026..10/12/2026 \"Synthetic date\""));
        QCOMPARE(m.rowCount(),1);
        QCOMPARE(m.rowRecord(0).value("date").toString(),QString("10/12/2026"));
        QCOMPARE(m.state().value("openingDate").toString(),QString("09/28/2026"));
        QCOMPARE(m.state().value("actionUndo").toMap().value("id"),undoId);
        QVERIFY(!m.state().value("canRedoAction").toBool());

        QVERIFY(format->setProperty("currentIndex",6));
        QVERIFY(QMetaObject::invokeMethod(format,"activated",Q_ARG(int,6)));
        QVERIFY(custom->setProperty("text","DD.MM.MM"));
        QVERIFY(!save->property("enabled").toBool());
        run(m,"date_format",{{"format","DD.MM.MM"}},false);
        QCOMPARE(m.state().value("dateFormat").toString(),QString("MM/DD/YYYY"));
        QVERIFY(custom->setProperty("text","DD.MM.YYYY"));
        QVERIFY(save->property("enabled").toBool());
        QVERIFY(QMetaObject::invokeMethod(save,"clicked"));
        QTRY_VERIFY(!m.busy());
        QCOMPARE(m.state().value("dateFormat").toString(),QString("DD.MM.YYYY"));
        QCOMPARE(m.rowRecord(0).value("date").toString(),QString("12.10.2026"));
        QCOMPARE(m.calendarPage("29.02.2028").value("iso").toString(),QString("2028-02-29"));
        QVERIFY(m.calendarPage("02/29/2028").contains("error"));
        run(m,"correct_opening",{{"date","27.09.2026"},{"amount","0.00"}});
        QCOMPARE(m.state().value("openingDate").toString(),QString("27.09.2026"));
        run(m,"undo_action",m.state().value("actionUndo").toMap());
        QCOMPARE(m.state().value("openingDate").toString(),QString("28.09.2026"));

        run(m,"close");run(m,"open",{{"path",path}});
        QCOMPARE(m.state().value("dateFormat").toString(),QString("DD.MM.YYYY"));
        QVERIFY(QMetaObject::invokeMethod(settings,"clicked"));
        QCOMPARE(format->property("currentText").toString(),QString("Custom…"));
        QCOMPARE(custom->property("text").toString(),QString("DD.MM.YYYY"));
        run(m,"close");
        auto gateway=storage::document_gateway();
        gateway->open(path.toStdString(),std::nullopt);
        QCOMPARE(gateway->repository().ledger(false).front().draft.date,std::string("2026-10-12"));
        QCOMPARE(gateway->repository().account().opening_date,std::string("2026-09-28"));
    }
    void setupCurrencyTypeAhead() {
        ImportModel model(storage::document_gateway());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("workflow", &model);
        engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTRY_VERIFY(model.error().contains("not found"));
        auto* newFile = window->findChild<QObject*>("newDataset");
        QVERIFY(newFile && QMetaObject::invokeMethod(newFile, "clicked"));
        QTRY_VERIFY(!model.busy());

        auto* currency = window->findChild<QQuickItem*>("setupCurrency");
        auto* date = window->findChild<QObject*>("setupDateFormat");
        QVERIFY(currency && date);
        auto* popup = currency->property("popup").value<QObject*>();
        QVERIFY(popup);
        auto* list = popup->property("contentItem").value<QQuickItem*>();
        QVERIFY(list);
        const auto codes = model.currencies();
        auto highlighted = [&] { return codes.value(list->property("currentIndex").toInt()); };
        auto selected = [&] { return currency->property("currentText").toString(); };
        auto highlightInView = [&] {
            auto* item = list->property("currentItem").value<QQuickItem*>();
            if (!item || !item->property("highlighted").toBool())
                return false;
            const auto top = item->mapToItem(list, QPointF()).y();
            return top >= -1 && top + item->height() <= list->height() + 1;
        };

        currency->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY(popup->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_U);
        QTest::keyClick(window, Qt::Key_S);
        QTest::keyClick(window, Qt::Key_D);
        QCOMPARE(highlighted(), QString("USD"));
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!popup->property("visible").toBool());
        QCOMPARE(selected(), QString("USD"));
        QCOMPARE(date->property("currentText").toString(), QString("MM/DD/YYYY"));

        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY(popup->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_C);
        QCOMPARE(highlighted(), QString("CAD"));
        QTRY_VERIFY_WITH_TIMEOUT(highlightInView(), 250);
        QCOMPARE(selected(), QString("USD"));
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!popup->property("visible").toBool());
        QCOMPARE(selected(), QString("USD"));

        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY(popup->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Z, Qt::ShiftModifier);
        QTest::keyClick(window, Qt::Key_A, Qt::ShiftModifier);
        QTest::keyClick(window, Qt::Key_R, Qt::ShiftModifier);
        QCOMPARE(highlighted(), QString("ZAR"));
        QTRY_VERIFY_WITH_TIMEOUT(highlightInView(), 250);
        QTest::qWait(700);
        QTest::keyClick(window, Qt::Key_C);
        QCOMPARE(highlighted(), QString("CAD"));
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(highlighted(), codes.at(codes.indexOf("CAD") + 1));
        QTest::keyClick(window, Qt::Key_Z);
        QTest::keyClick(window, Qt::Key_A);
        QTest::keyClick(window, Qt::Key_R);
        QCOMPARE(highlighted(), QString("ZAR"));
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_VERIFY(!popup->property("visible").toBool());
        QCOMPARE(selected(), QString("ZAR"));
        QCOMPARE(date->property("currentText").toString(), QString("YYYY-MM-DD"));
    }
    void welcomeFlow() {
        QTemporaryDir dir;const auto missing=dir.path()+"/missing.ispentit";
        QSettings().setValue("datasetPath",missing);
        ImportModel m(storage::document_gateway());
        QCOMPARE(QFileInfo(m.suggestedPath()).fileName(),QString("iSpentIt.ispentit"));
        QCOMPARE(m.datasetFilename("Stefan.0001"),QString("Stefan.0001.ispentit"));
        QCOMPARE(m.datasetFilename("Stefan.ISPENTIT"),QString("Stefan.ISPENTIT"));
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        QTRY_VERIFY(m.error().contains("not found"));QVERIFY(!m.state().value("active").toBool());
        auto find=[&](const char* name){return root->findChild<QObject*>(name);};
        auto click=[&](const char* name){return QMetaObject::invokeMethod(find(name),"clicked");};
        QVERIFY(!find("openPublicDataset")->property("visible").toBool());
        QVERIFY(!find("openProtectedDataset")->property("visible").toBool());
        auto* logo=find("welcomeLogo");QVERIFY(logo);
        QTRY_COMPARE(logo->property("status").toInt(),1); // Image.Ready
        // Cocoa supports application-local appearance overrides; offscreen does not.
        if(QGuiApplication::platformName() == "cocoa") {
            auto* hints=QGuiApplication::styleHints();
            hints->setColorScheme(Qt::ColorScheme::Dark);
            QTRY_VERIFY(logo->property("source").toUrl().path().endsWith("iSpentIt_dark_256.png"));
            QTRY_COMPARE(logo->property("status").toInt(),1);
            if(qEnvironmentVariableIsSet("ISPENTIT_WELCOME_DARK_SCREENSHOT")){QTest::qWait(100);QVERIFY(qobject_cast<QQuickWindow*>(root)->grabWindow().save(qEnvironmentVariable("ISPENTIT_WELCOME_DARK_SCREENSHOT")));}
            hints->setColorScheme(Qt::ColorScheme::Light);
            QTRY_VERIFY(logo->property("source").toUrl().path().endsWith("iSpentIt_light_256.png"));
            QTRY_COMPARE(logo->property("status").toInt(),1);
            hints->unsetColorScheme();
        }
        if(qEnvironmentVariableIsSet("ISPENTIT_WELCOME_SCREENSHOT")){QTest::qWait(100);QVERIFY(qobject_cast<QQuickWindow*>(root)->grabWindow().save(qEnvironmentVariable("ISPENTIT_WELCOME_SCREENSHOT")));}
        QVERIFY(click("newDataset"));QTRY_VERIFY(!m.busy());
        QCOMPARE(find("initialAccountName")->property("text").toString(),QString("iSpentIt"));
        QCOMPARE(find("setupCurrency")->property("currentText").toString(),QString("CAD"));
        QVERIFY(find("passwordProtection")->property("checked").toBool());
        QVERIFY(find("defaultCategories")->property("checked").toBool());
        QCOMPARE(find("setupDateFormat")->property("currentText").toString(),QString("YYYY-MM-DD"));
        find("setupCurrency")->setProperty("currentIndex",m.currencies().indexOf("USD"));QVERIFY(QMetaObject::invokeMethod(find("setupCurrency"),"activated",Q_ARG(int,m.currencies().indexOf("USD"))));
        QCOMPARE(find("setupDateFormat")->property("currentText").toString(),QString("MM/DD/YYYY"));
        find("setupDateFormat")->setProperty("currentIndex",1);QVERIFY(QMetaObject::invokeMethod(find("setupDateFormat"),"activated",Q_ARG(int,1)));
        find("setupCurrency")->setProperty("currentIndex",m.currencies().indexOf("CAD"));QVERIFY(QMetaObject::invokeMethod(find("setupCurrency"),"activated",Q_ARG(int,m.currencies().indexOf("CAD"))));
        QCOMPARE(find("setupDateFormat")->property("currentText").toString(),QString("YYYYMMDD"));
        auto* popup=find("setupCurrency")->property("popup").value<QObject*>();QVERIFY(popup);QVERIFY(QMetaObject::invokeMethod(popup,"open"));
        auto* bar=popup->findChild<QQuickItem*>("comboScrollBar");QVERIFY(bar);QTRY_VERIFY(bar->isVisible() && bar->height()>30);
        QVERIFY(bar->property("interactive").toBool());QVERIFY(bar->width()>=16);
        const auto oldPosition=bar->property("position").toDouble();
        const auto thumb=bar->property("visualPosition").toDouble()+bar->property("visualSize").toDouble()/2;
        auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,bar->mapToScene(QPointF(bar->width()/2,bar->height()*thumb)).toPoint());
        QTest::mouseMove(window,bar->mapToScene(QPointF(bar->width()/2,bar->height()*0.8)).toPoint(),30);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,bar->mapToScene(QPointF(bar->width()/2,bar->height()*0.8)).toPoint());
        QTRY_VERIFY(bar->property("position").toDouble()!=oldPosition);
        if(qEnvironmentVariableIsSet("ISPENTIT_SETUP_SCREENSHOT")){QTest::qWait(100);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_SETUP_SCREENSHOT")));}
        QVERIFY(QMetaObject::invokeMethod(popup,"close"));
        if(qEnvironmentVariableIsSet("ISPENTIT_SETUP_SCREENSHOT")){
            auto* flick=find("welcomeScreen")->property("contentItem").value<QObject*>();QVERIFY(flick);
            flick->setProperty("contentY",std::max(0.0,flick->property("contentHeight").toDouble()-flick->property("height").toDouble()));
            QTest::qWait(200);QVERIFY(qobject_cast<QQuickWindow*>(root)->grabWindow().save(qEnvironmentVariable("ISPENTIT_SETUP_SCREENSHOT")));
        }
        const auto path=dir.path()+"/created.ispentit";find("datasetPath")->setProperty("text",path);
        QVERIFY(click("createDataset"));QTRY_VERIFY(!m.busy());QVERIFY(m.error().contains("Enter a password"));QVERIFY(!QFile::exists(path));
        find("newDatasetPassword")->setProperty("text","synthetic-password");find("confirmDatasetPassword")->setProperty("text","synthetic-password");
        QVERIFY(click("createDataset"));QTRY_VERIFY(!m.busy());QVERIFY2(m.state().value("active").toBool(),qPrintable(m.error()));
        run(m,"close");QTRY_VERIFY(m.state().value("unlockRequired").toBool());
        QVERIFY(m.error().isEmpty());QVERIFY(find("openProtectedDataset")->property("visible").toBool());
        QFile protectedFile(path);QVERIFY(protectedFile.open(QIODevice::ReadOnly));const auto protectedBytes=protectedFile.readAll();protectedFile.close();
        find("unlockPassword")->setProperty("text","");
        QVERIFY(click("openProtectedDataset"));QTRY_VERIFY(!m.busy());
        QCOMPARE(m.error(),QString("Enter a password."));
        QCOMPARE(find("welcomeError")->property("text").toString(),QString("Enter a password."));
        QVERIFY(find("welcomeError")->property("visible").toBool());
        QVERIFY(!find("welcomeErrorHelp")->property("visible").toBool());
        QVERIFY(m.state().value("unlockRequired").toBool());
        QVERIFY(!m.state().value("active").toBool());
        QVERIFY(find("unlockPassword")->property("visible").toBool());
        QVERIFY(find("openProtectedDataset")->property("visible").toBool());
        QVERIFY(protectedFile.open(QIODevice::ReadOnly));QCOMPARE(protectedFile.readAll(),protectedBytes);protectedFile.close();
        find("unlockPassword")->setProperty("text",QString(64,QLatin1Char('a')));
        QVERIFY(click("openProtectedDataset"));QTRY_VERIFY(!m.busy());
        QVERIFY(!m.error().contains("64"));
        QVERIFY(m.state().value("unlockRequired").toBool());
        QVERIFY(find("unlockPassword")->property("visible").toBool());
        QVERIFY(!find("welcomeErrorHelp")->property("visible").toBool());
        find("unlockPassword")->setProperty("text",QString(65,QLatin1Char('a')));
        QVERIFY(click("openProtectedDataset"));QTRY_VERIFY(!m.busy());
        QCOMPARE(m.error(),QString("Use a password of 1 to 64 characters."));
        QCOMPARE(find("welcomeError")->property("text").toString(),QString("Use a password of 1 to 64 characters."));
        QVERIFY(find("welcomeErrorHelp")->property("visible").toBool());
        QVERIFY(m.state().value("unlockRequired").toBool());
        QVERIFY(find("unlockPassword")->property("visible").toBool());
        QVERIFY(protectedFile.open(QIODevice::ReadOnly));QCOMPARE(protectedFile.readAll(),protectedBytes);protectedFile.close();
        find("unlockPassword")->setProperty("text","wrong");QVERIFY(QMetaObject::invokeMethod(find("unlockPassword"),"accepted"));QTRY_VERIFY(!m.busy());QVERIFY(!m.error().isEmpty());QVERIFY(!m.state().value("active").toBool());
        QVERIFY(m.state().value("unlockRequired").toBool());QVERIFY(find("unlockPassword")->property("visible").toBool());
        find("unlockPassword")->setProperty("text","synthetic-password");QVERIFY(QMetaObject::invokeMethod(find("unlockPassword"),"accepted"));QTRY_VERIFY(!m.busy());QVERIFY(m.state().value("active").toBool());
        run(m,"close");QTRY_VERIFY(m.state().value("unlockRequired").toBool());
        QVERIFY(click("newDataset"));QTRY_VERIFY(!m.busy());find("datasetPath")->setProperty("text",path);find("passwordProtection")->setProperty("checked",false);
        QFile file(path);QVERIFY(file.open(QIODevice::ReadOnly));const auto before=file.readAll();file.close();
        QVERIFY(click("createDataset"));QTRY_VERIFY(!m.busy());QVERIFY(m.state().value("overwriteRequired").toBool());
        QVERIFY(file.open(QIODevice::ReadOnly));QCOMPARE(file.readAll(),before);file.close();
        QVERIFY(QMetaObject::invokeMethod(find("overwriteDatasetDialog"),"reject"));
        QVERIFY(file.open(QIODevice::ReadOnly));QCOMPARE(file.readAll(),before);file.close();
        QVERIFY(click("createDataset"));QTRY_VERIFY(!m.busy());QVERIFY(click("confirmOverwriteDataset"));QTRY_VERIFY(!m.busy());
        QVERIFY2(m.state().value("active").toBool(),qPrintable(m.error()));QCOMPARE(m.state().value("name").toString(),QString("iSpentIt"));
        run(m,"close");QTRY_VERIFY(m.state().value("canOpen").toBool());QVERIFY(!m.state().value("unlockRequired").toBool());
        QVERIFY(!m.state().value("active").toBool());QVERIFY(click("openPublicDataset"));QTRY_VERIFY(!m.busy());QVERIFY(m.state().value("active").toBool());
    }
    void cancellationBoundaries() {
        QTemporaryDir dir; const auto path=dir.path()+"/doc";
        ImportModel m(storage::document_gateway());create(m,path);run(m,"close");
        const auto startup=QSettings().value("datasetPath");
        bool requested=false;
        auto cancel=connect(&m,&ImportModel::changed,&m,[&]{if(m.canCancel() && !requested){requested=true;m.requestCancel();}});
        run(m,"open",{{"path",path}},false);
        QVERIFY(requested);QVERIFY(m.error().contains("cancelled"));QVERIFY(!m.state().value("active").toBool());
        QCOMPARE(QSettings().value("datasetPath"),startup);
        disconnect(cancel);run(m,"open",{{"path",path}});
        const auto source=fixture(dir.path(),"D1/1/2026\nT1.00\nPSynthetic\n^\n");
        requested=false;
        cancel=connect(&m,&ImportModel::changed,&m,[&]{if(m.canCancel() && !requested){requested=true;m.requestCancel();}});
        run(m,"import",{{"path",source},{"profile","DMY"}},false);
        QVERIFY(requested);QVERIFY(m.state().value("batches").toList().isEmpty());
        disconnect(cancel);run(m,"import",{{"path",source},{"profile","DMY"}});
        run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        auto edit=selected(m).value("draft").toMap();edit["total"]="2.00";
        auto splits=edit.value("splits").toList();auto allocation=splits[0].toMap();allocation["amount"]="2.00";splits[0]=allocation;edit["splits"]=splits;run(m,"save",edit);
        const auto saved=selected(m);const auto pending=m.state().value("pending");
        requested=false;cancel=connect(&m,&ImportModel::changed,&m,[&]{if(m.canCancel() && !requested){requested=true;m.requestCancel();}});
        run(m,"import",{{"path",source},{"profile","DMY"}},false);disconnect(cancel);
        QCOMPARE(selected(m),saved);QCOMPARE(m.state().value("pending"),pending);QCOMPARE(m.state().value("projected").toString(),"2.00");
        run(m,"close");run(m,"open",{{"path",path}});QCOMPARE(m.state().value("projected").toString(),"2.00");
        bool sealed=false;
        auto late=connect(&m,&ImportModel::changed,&m,[&]{if(m.busy()){sealed=true;QVERIFY(!m.canCancel());m.requestCancel();QVERIFY(!m.cancellationRequested());}});
        run(m,"commit");disconnect(late);QVERIFY(sealed);QCOMPARE(m.state().value("committed").toString(),"2.00");
    }
    void cancelledOpenActivation() {
        QTemporaryDir dir;const auto path=dir.path()+"/doc";
        auto gateway=std::make_unique<OutcomeGateway>();auto* injected=gateway.get();
        ImportModel m(std::move(gateway));create(m,path);run(m,"close");
        QSettings().setValue("datasetPath",dir.path()+"/previous");const auto prior=QSettings().value("datasetPath");
        injected->cancelAfterOpen=true;run(m,"open",{{"path",path}},false);
        QVERIFY(!m.state().value("active").toBool());QCOMPARE(QSettings().value("datasetPath"),prior);
        QVERIFY(m.error().contains("cancelled"));
        {auto independent=storage::document_gateway();independent->open(path.toStdString(),std::nullopt);independent->close();}
        injected->cancelAfterOpen=false;run(m,"open",{{"path",path}});QVERIFY(m.state().value("active").toBool());
    }
    void controlledStorageOpen() {
        QTemporaryDir dir;const auto path=(std::filesystem::canonical(dir.path().toStdString())/"doc").string();
        {auto store=storage::ImportStore::create(path,"synthetic","Account",Currency("CAD"),"2026-01-01");
         store.ingest("one","D1/1/2026\nT1.00\nPSynthetic\n^\n",qif::DateOrder::dmy);}
        QFile file(QString::fromStdString(path));QVERIFY(file.open(QIODevice::ReadOnly));const auto original=file.readAll();file.close();
        for(const auto phase:{"Opening file","Checking file","Checking imported transactions","Verifying category history","Verifying baseline and session changes"}) {
            app::OperationContext context;bool reached=false;
            context.progress=[&](std::string_view value){if(value==phase){reached=true;context.request();}};
            QVERIFY_THROWS_EXCEPTION(app::OperationCancelled,storage::ImportStore::open(path,"synthetic",&context));
            QVERIFY(reached);
            {auto store=storage::ImportStore::open(path,"synthetic");QCOMPARE(store.batches().size(),std::size_t(1));}
            QVERIFY(file.open(QIODevice::ReadOnly));QCOMPARE(file.readAll(),original);file.close();
        }
    }
    void commitOutcomeRecovery() {
        for(auto fault:{OutcomeGateway::before,OutcomeGateway::after,OutcomeGateway::unknown}) {
            QTemporaryDir dir;const auto path=dir.path()+"/doc";
            auto gateway=std::make_unique<OutcomeGateway>();auto* injected=gateway.get();
            ImportModel m(std::move(gateway));create(m,path);
            const auto source=fixture(dir.path(),"D1/1/2026\nT1.00\nPSynthetic\n^\n");
            run(m,"import",{{"path",source},{"profile","DMY"}});
            run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
            injected->fault=fault;run(m,"commit",{},fault==OutcomeGateway::after);
            if(fault==OutcomeGateway::before) {QVERIFY(m.state().value("active").toBool());QCOMPARE(m.state().value("committed").toString(),"0.00");QVERIFY(!m.state().value("pending").toMap().isEmpty());}
            if(fault==OutcomeGateway::after) {QCOMPARE(m.state().value("newTransactions").toInt(),0);QCOMPARE(m.state().value("committed").toString(),"1.00");}
            if(fault==OutcomeGateway::unknown) {QVERIFY(!m.state().value("active").toBool());QVERIFY(m.error().contains("could not confirm"));}
            injected->fault=OutcomeGateway::none;
            if(m.state().value("active").toBool())run(m,"close");
            run(m,"open",{{"path",path}});
            if(fault==OutcomeGateway::before) run(m,"commit");
            QCOMPARE(m.state().value("committed").toString(),"1.00");QCOMPARE(m.rowCount(),2);
            QCOMPARE(m.state().value("newTransactions").toInt(),0);
        }
    }
    void groupOutcomeRecovery() {
        for(const auto& action:{QString("capture"),QString("resume"),QString("abort")})for(const auto fault:{OutcomeGateway::before,OutcomeGateway::after,OutcomeGateway::unknown}) {
            QTemporaryDir dir;auto gateway=std::make_unique<OutcomeGateway>();auto* seam=gateway.get();ImportModel m(std::move(gateway));const auto path=dir.path()+"/doc";create(m,path);
            const auto file=fixture(dir.path(),"!Account\nNSynthetic source\nTBank\nB10\n^\n!Type:Bank\nD1/1/2026\nT10\n^\n");run(m,"import",{{"path",file},{"profile","DMY"}});
            QVariantMap mapping{{"source",0},{"create",true},{"useReportedOpening",false},{"currency","CAD"},{"date","2026-01-01"}};QVariantMap args{{"mappings",QVariantList{mapping}}};
            if(action=="abort")run(m,"map_import",args);
            seam->fault=fault;seam->groupFaultAction=action;QString command="map_import";
            if(action=="abort"){command="group_abort";args={{"group",m.state().value("importGroup").toMap().value("id")}};}
            run(m,command,args,fault==OutcomeGateway::after);
            if(m.diagnosticsEnabled() && action=="resume" && fault==OutcomeGateway::before) {
                const auto observed=diagnostics::Collector::instance().snapshot();
                QCOMPARE(observed.latest.result,diagnostics::Result::failed);
                QCOMPARE(observed.latest.persistence,diagnostics::Persistence::confirmed_saved);
                QCOMPARE(observed.latest.presentation,diagnostics::Presentation::model_applied);
            }
            if(fault==OutcomeGateway::unknown)QVERIFY(!m.state().value("active").toBool());
            else if(fault==OutcomeGateway::before && action=="capture"){QCOMPARE(m.state().value("accounts").toList().size(),1);seam->fault=OutcomeGateway::none;run(m,"map_import",args);}
            if(m.state().value("active").toBool())run(m,"close");
            seam->fault=OutcomeGateway::none;seam->groupFaultAction.clear();seam->attempted=false;run(m,"open",{{"path",path}});
            QCOMPARE(m.state().value("accounts").toList().size(),((action=="capture" && fault==OutcomeGateway::unknown) || (action=="resume" && fault==OutcomeGateway::before))?1:2);
        }
        for(bool selectionFailure:{false,true}) {
            QTemporaryDir dir;auto gateway=std::make_unique<OutcomeGateway>();auto* seam=gateway.get();ImportModel m(std::move(gateway));const auto path=dir.path()+"/doc";create(m,path);
            run(m,"import",{{"path",fixture(dir.path(),"!Account\nNSynthetic source\nTBank\n^\n!Type:Bank\nD1/1/2026\nT1\n^\n")},{"profile","DMY"}});seam->groupFaultAction="capture";seam->failAccountRefresh=!selectionFailure;seam->failAccountSelection=selectionFailure;
            run(m,"map_import",{{"mappings",QVariantList{QVariantMap{{"source",0},{"create",true},{"useReportedOpening",false},{"currency","CAD"},{"date","2026-01-01"}}}}},false);QVERIFY(!m.state().value("active").toBool());QVERIFY(m.error().contains("saved"));
            seam->attempted=false;seam->failAccountRefresh=false;seam->failAccountSelection=false;run(m,"open",{{"path",path}});QCOMPARE(m.state().value("accounts").toList().size(),selectionFailure?1:2);
        }
    }
    void groupedCancellationAndMappingPersistence() {
        QTemporaryDir dir;auto gateway=std::make_unique<OutcomeGateway>();auto* seam=gateway.get();ImportModel m(std::move(gateway));const auto path=dir.path()+"/document";create(m,path);
        run(m,"create_account",{{"id","2"},{"name","JPY workspace"},{"currency","JPY"},{"date","2026-01-01"}});
        const auto file=fixture(dir.path(),"!Account\nNSynthetic retained\nTBank\n^\n!Type:Bank\nD1/1/2026\nT1\n^\n");run(m,"import",{{"path",file},{"profile","DMY"}});QCOMPARE(m.state().value("importPlan").toList()[0].toMap().value("currency").toString(),"CAD");
        seam->cancelGroupResume=true;run(m,"map_import",{{"mappings",QVariantList{QVariantMap{{"source",0},{"create",true},{"useReportedOpening",false},{"currency","CAD"},{"date","2026-01-01"}}}}},false);QVERIFY(m.error().contains("Import cancelled"));QVERIFY(!m.state().value("pending").toMap().value("processingIncomplete").toBool());QCOMPARE(m.state().value("accounts").toList().size(),2);
        seam->cancelGroupResume=false;run(m,"import",{{"path",file},{"profile","DMY"}});run(m,"map_import",{{"mappings",QVariantList{QVariantMap{{"source",0},{"create",true},{"useReportedOpening",false},{"currency","CAD"},{"date","2026-01-01"}}}}});QCOMPARE(m.state().value("accounts").toList().size(),3);run(m,"group_abort",{{"group",m.state().value("importGroup").toMap().value("id")}});QCOMPARE(m.state().value("accounts").toList().size(),3);
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        QByteArray list;for(int i=0;i<20;++i)list+="!Account\nNSynthetic list "+QByteArray::number(i)+"\nTBank\n^\n";run(m,"import",{{"path",fixture(dir.path(),list)},{"profile","DMY"}});
        QTRY_VERIFY(visualItem(window->contentItem(),"sourceAccountChoice_0"));auto* choice=visualItem(window->contentItem(),"sourceAccountChoice_0");choice->setProperty("currentIndex",1);QVERIFY(QMetaObject::invokeMethod(choice,"activated",Q_ARG(int,1)));
        QTRY_VERIFY(visualItem(window->contentItem(),"sourceCurrency_0"));auto* currency=visualItem(window->contentItem(),"sourceCurrency_0");const int yen=static_cast<int>(m.currencies().indexOf("JPY"));currency->setProperty("currentIndex",yen);QVERIFY(QMetaObject::invokeMethod(currency,"activated",Q_ARG(int,yen)));
        auto* view=visualItem(window->contentItem(),"sourceAccountMappingList");QVERIFY(view);QVERIFY(QMetaObject::invokeMethod(view,"positionViewAtIndex",Q_ARG(int,19),Q_ARG(int,0)));QTest::qWait(100);QVERIFY(QMetaObject::invokeMethod(view,"positionViewAtIndex",Q_ARG(int,0),Q_ARG(int,0)));QTRY_VERIFY(visualItem(window->contentItem(),"sourceAccountChoice_0"));QCOMPARE(visualItem(window->contentItem(),"sourceAccountChoice_0")->property("currentIndex").toInt(),1);QCOMPARE(visualItem(window->contentItem(),"sourceCurrency_0")->property("currentText").toString(),"JPY");run(m,"cancel_import_mapping");
    }
    void mappedTransferBlockers() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());
        auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);create(m,dir.path()+"/doc");
        QByteArray input="!Account\nNA\nTBank\n^\n!Type:Bank\n";
        for(int i=0;i<41;++i)input+="D2026-01-01\nT-1\nPOrdinary\n^\n";
        for(int i=0;i<73;++i)input+="D2026-01-02\nT-10\nL[B]\n^\n";
        input+="!Account\nNB\nTBank\n^\n!Type:Bank\nD2026-01-03\nT10\nL[A]\n^\n";
        run(m,"import",{{"path",fixture(dir.path(),input)},{"profile","DMY"}});
        QVariantList mappings{QVariantMap{{"source",0},{"create",true},{"useReportedOpening",false},{"currency","CAD"},{"date","2026-01-01"}},QVariantMap{{"source",1},{"create",true},{"useReportedOpening",false},{"currency","CAD"},{"date","2026-01-01"}}};run(m,"map_import",{{"mappings",mappings}});
        QCOMPARE(m.state().value("importGroup").toMap().value("unresolvedTransfers").toInt(),0);
        const auto questions=m.state().value("reviewQuestions").toList();
        int transferCards=0;
        QSet<int> withdrawals;
        QVariantMap target;
        for(const auto& value:questions) {
            const auto question=value.toMap();
            if(question.value("kind").toString()!="link")continue;
            ++transferCards;
            QVERIFY(!question.value("waitingLink").toString().isEmpty());
            const auto rows=question.value("rows").toList();
            QCOMPARE(rows.size(),2);
            const auto withdrawal=rows.front().toMap();
            const auto deposit=rows.back().toMap();
            QCOMPARE(withdrawal.value("accountName").toString(),"A");
            QCOMPARE(deposit.value("accountName").toString(),"B");
            QCOMPARE(deposit.value("ordinal").toInt(),0);
            withdrawals.insert(withdrawal.value("ordinal").toInt());
            target=withdrawal;
        }
        QCOMPARE(transferCards,73);
        QCOMPARE(withdrawals.size(),73);
        for(int ordinal=41;ordinal<114;++ordinal)QVERIFY(withdrawals.contains(ordinal));
        QVERIFY(!m.state().value("acceptanceWarnings").toList().isEmpty());
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));
        QTRY_COMPARE(window->property("currentPage").toString(),"review");
        auto* list=visualItem(window->contentItem(),"reviewQuestions");QVERIFY(list);QVERIFY(QMetaObject::invokeMethod(list,"positionViewAtEnd"));QTRY_VERIFY(list->property("contentY").toDouble()>20);
        const auto reviewOffset=list->property("contentY").toDouble();
        QVERIFY(QMetaObject::invokeMethod(window,"inspectReviewTransaction",Q_ARG(QVariant,target),Q_ARG(QVariant,false)));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
        QCOMPARE(window->property("currentPage").toString(),"ledger");QVERIFY(window->property("editorClosed").toBool());
        const auto shown=m.occurrenceIndex(target.value("batch").toString(),target.value("ordinal").toInt());
        QVERIFY(shown>=0);QCOMPARE(m.state().value("selectionIndex").toInt(),shown);
        auto* back=visualItem(window->contentItem(),"navigationBack");QVERIFY(back && back->property("enabled").toBool());
        QVERIFY(QMetaObject::invokeMethod(back,"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QCOMPARE(window->property("currentPage").toString(),"review");
        QTRY_VERIFY(qAbs(list->property("contentY").toDouble()-reviewOffset)<1.0);
    }

    void mappingOpeningInvalidReport() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());create(m,dir.path()+"/doc");
        run(m,"import",{{"path",fixture(dir.path(),"!Account\nNNew account\nTBank\nBinvalid\n^\n!Type:Bank\nDinvalid\nT10\n^\n")},{"profile","DMY"}});
        const auto plan=m.state().value("importPlan").toList();QCOMPARE(plan[0].toMap().value("openingDate").toString(),"1900-01-01");QVERIFY(plan[0].toMap().value("offerReportedOpening").toBool());
        QVariantMap missing{{"source",0},{"create",true},{"currency","CAD"},{"date","1900-01-01"}};
        run(m,"map_import",{{"mappings",QVariantList{missing}}},false);QVERIFY(m.error().contains("Choose zero or the reported"));QCOMPARE(m.state().value("accounts").toList().size(),1);
        QVariantMap mapping{{"source",0},{"create",true},{"currency","CAD"},{"date","1900-01-01"},{"useReportedOpening",true}};run(m,"map_import",{{"mappings",QVariantList{mapping}}},false);QCOMPARE(m.state().value("accounts").toList().size(),1);
        mapping["useReportedOpening"]=false;run(m,"map_import",{{"mappings",QVariantList{mapping}}});QCOMPARE(m.state().value("opening").toString(),"0.00");QVERIFY(m.state().value("groupOpeningFixed").toBool());QVERIFY(m.state().value("importGroup").toMap().value("unresolved").toInt()>0);
    }
    void mappingOpeningChoices() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);create(m,dir.path()+"/doc");run(m,"opening",{{"date","2000-01-01"},{"amount","7.00"}});
        const QByteArray input="!Account\nNNew account\nTBank\nB100\n^\n!Type:Bank\nD2010-01-01\nT10\n^\nD2009-01-01\nT20\n^\n!Account\nNEmpty account\nTBank\nB0\n^\n!Type:Bank\n!Account\nNExisting export\nTBank\n^\n!Type:Bank\nD2001-01-01\nT1\n^\n";
        run(m,"import",{{"path",fixture(dir.path(),input)},{"profile","DMY"}});const auto plan=m.state().value("importPlan").toList();QCOMPARE(plan.size(),3);QCOMPARE(plan[0].toMap().value("openingDate").toString(),"2008-12-31");QCOMPARE(plan[1].toMap().value("openingDate").toString(),"1900-01-01");QVERIFY(plan[0].toMap().value("offerReportedOpening").toBool());QVERIFY(!plan[1].toMap().value("offerReportedOpening").toBool());QVERIFY(!plan[2].toMap().value("offerReportedOpening").toBool());
        auto* dialog=window->findChild<QObject*>("importAccountMapping");
        QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("opened").toBool());
        for(int source=0;source<3;++source) {
            const auto name="sourceAccountChoice_"+QString::number(source);
            QTRY_VERIFY(visualItem(window->contentItem(),name));
            auto* choice=visualItem(window->contentItem(),name);
            const int destination=source<2?1:2;
            QVERIFY(choice->setProperty("currentIndex",destination));
            QVERIFY(QMetaObject::invokeMethod(choice,"activated",Q_ARG(int,destination)));
        }
        QTRY_VERIFY(visualItem(window->contentItem(),"sourceOpeningDate_0"));
        QCOMPARE(visualItem(window->contentItem(),"sourceOpeningDate_0")->property("text").toString(),"2008-12-31");
        QTRY_VERIFY(visualItem(window->contentItem(),"sourceOpeningBalance_0"));
        auto* balance=visualItem(window->contentItem(),"sourceOpeningBalance_0");
        QVERIFY(balance->isVisible());
        QCOMPARE(balance->property("count").toInt(),2);
        QCOMPARE(balance->property("currentIndex").toInt(),0);
        QVERIFY(balance->setProperty("currentIndex",1));
        QVERIFY(QMetaObject::invokeMethod(balance,"activated",Q_ARG(int,1)));
        if(qEnvironmentVariableIsSet("ISPENTIT_MAPPING_CAPTURE")){QTest::qWait(100);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_MAPPING_CAPTURE")));}
        auto* confirm=visualItem(window->contentItem(),"confirmImportMappings");
        QTRY_VERIFY(confirm && confirm->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(confirm,"clicked"));
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
        QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("opening").toString(),"100.00");QCOMPARE(m.state().value("openingDate").toString(),"2008-12-31");QCOMPARE(m.state().value("balance").toString(),"130.00");QVERIFY(!m.state().value("groupCreated").toBool());QVERIFY(!visualItem(window->contentItem(),"openingSetup"));QCOMPARE(m.state().value("importGroup").toMap().value("unresolved").toInt(),0);
        run(m,"select_account",{{"id","3"}});QCOMPARE(m.state().value("opening").toString(),"0.00");QCOMPARE(m.state().value("openingDate").toString(),"1900-01-01");QVERIFY(!m.state().value("groupCreated").toBool());
        run(m,"select_account",{{"id","1"}});QCOMPARE(m.state().value("opening").toString(),"7.00");QCOMPARE(m.state().value("openingDate").toString(),"2000-01-01");run(m,"commit");run(m,"close");run(m,"open",{{"path",dir.path()+"/doc"}});run(m,"select_account",{{"id","2"}});QCOMPARE(m.state().value("balance").toString(),"130.00");
    }
    void mappedTransferImport() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());
        auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);create(m,dir.path()+"/doc");
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Cat\nNA\nE\n^\nNFees\nE\n^\n!Account\nNA\nTBank\n^\n!Type:Bank\nD2026-01-02\nT-10.25\nSB\n$-10\nSFees\n$-0.25\n^\nD2026-01-02\nT-10.25\nSB\n$-10\nSFees\n$-0.25\n^\n!Account\nNB\nTBank\n^\n!Type:Bank\nD2026-01-02\nT10\nL[A]\n^\nD2026-01-02\nT10\nL[A]\n^\n")},{"profile","DMY"}});
        QVariantList mappings{QVariantMap{{"source",0},{"create",true},{"useReportedOpening",false},{"currency","CAD"},{"date","2026-01-01"}},QVariantMap{{"source",1},{"create",true},{"useReportedOpening",false},{"currency","CAD"},{"date","2026-01-01"}}};
        run(m,"map_import",{{"mappings",mappings}});
        QCOMPARE(m.state().value("accountCategories").toList().size(),3);
        auto group=m.state().value("importGroup").toMap();QCOMPARE(group.value("unresolvedTransfers").toInt(),0);QCOMPARE(group.value("unresolved").toInt(),0);QCOMPARE(group.value("blockers").toList().size(),0);QCOMPARE(m.state().value("transfers").toList().size(),2);
        QVERIFY(!visualItem(window->contentItem(),"showImportBlockers"));
        QVERIFY(!visualItem(window->contentItem(),"resolveMappedTransfers")->property("visible").toBool());
        QVERIFY(!root->findChild<QObject*>("confirmGroupOpening"));
        run(m,"group_resolve_transfers",{{"group",group.value("id")}});QCOMPARE(m.state().value("transfers").toList().size(),2);
        QVERIFY(m.state().value("importGroup").toMap().value("ready").toBool());run(m,"commit");run(m,"select_account",{{"id","3"}});QCOMPARE(m.state().value("committed").toString(),"20.00");
        run(m,"select_account",{{"id","2"}});QCOMPARE(m.state().value("committed").toString(),"-20.50");QCOMPARE(m.state().value("newTransactions").toInt(),0);
    }
    void multiAccountImport() {
        QTemporaryDir dir;const auto path=dir.path()+"/document";ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());
        auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);create(m,path);
        const auto file=fixture(dir.path(),"!Type:Cat\nNFood\nE\nDImported source description\n^\nNUnused/Category\nI\n^\n!Account\nNSynthetic wallet\nTCash\nB50\n^\n!Type:Cash\nD2026-01-01\nTbad\nPSynthetic shop\rRepeated text\rTnot-an-amount\nLFood/Class\n^\n!Account\nNSynthetic card\nTCCard\nB-10\n^\n!Type:CCard\nD2026-01-02\nT-10\n^\n");
        run(m,"import",{{"path",file},{"profile","DMY"}});QCOMPARE(m.state().value("importPlan").toList().size(),2);QCOMPARE(m.state().value("accounts").toList().size(),1);
        auto* popup=root->findChild<QObject*>("importAccountMapping");QVERIFY(popup);QTRY_VERIFY(popup->property("visible").toBool());
        QVariantList mappings{QVariantMap{{"source",0},{"create",true},{"useReportedOpening",false},{"currency","CAD"},{"date","2026-01-01"}},QVariantMap{{"source",1},{"create",true},{"useReportedOpening",false},{"currency","CAD"},{"date","2026-01-01"}}};
        for(int i=0;i<2;++i){const auto name="sourceAccountChoice_"+QString::number(i);QTRY_VERIFY(visualItem(window->contentItem(),name));auto* choice=visualItem(window->contentItem(),name);QVERIFY(choice->setProperty("currentIndex",1));QVERIFY(QMetaObject::invokeMethod(choice,"activated",Q_ARG(int,1)));}
        if(qEnvironmentVariableIsSet("ISPENTIT_GROUP_MAPPING_SCREENSHOT")){QTest::qWait(100);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_GROUP_MAPPING_SCREENSHOT")));}
        QTRY_VERIFY(visualItem(window->contentItem(),"confirmImportMappings"));QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"confirmImportMappings"),"clicked"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));QCOMPARE(m.state().value("accounts").toList().size(),3);QVERIFY(m.state().value("importPlan").toList().isEmpty());
        QTRY_VERIFY(visualItem(window->contentItem(),"groupRepairProgress"));QVERIFY(visualItem(window->contentItem(),"groupRepairProgress")->property("text").toString().contains("0 / 1"));QCOMPARE(visualItem(window->contentItem(),"durableDate")->property("text").toString(),QString("2026-01-01"));
        if(qEnvironmentVariableIsSet("ISPENTIT_GROUP_REVIEW_SCREENSHOT")){QTest::qWait(100);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_GROUP_REVIEW_SCREENSHOT")));}
        QCOMPARE(m.state().value("categories").toList().size(),0);
        QCOMPARE(m.state().value("importGroup").toMap().value("categories").toList().size(),2);
        QVERIFY(!root->findChild<QObject*>("reviewImportedCategories"));
        QVERIFY(!root->findChild<QObject*>("importCategoriesDialog"));
        for(const auto& item:m.state().value("importCategoryDecisions").toList()){const auto d=item.toMap();run(m,"resolve_import_categories",{{"source",d.value("source")},{"selected",d.value("names")}});}
        QCOMPARE(visualItem(window->contentItem(),"durablePayee")->property("text").toString(),QString("Synthetic shop\rRepeated text\rTnot-an-amount"));
        auto group=m.state().value("importGroup").toMap();QCOMPARE(group.value("repairs").toInt(),1);QCOMPARE(group.value("amountRepairs").toInt(),1);QCOMPARE(group.value("done").toInt(),0);
        auto edit=selected(m).value("draft").toMap();edit["total"]="10.00";auto parts=edit.value("splits").toList();auto part=parts[0].toMap();part["amount"]="10.00";parts[0]=part;edit["splits"]=parts;
        run(m,"save",edit);run(m,"decide");QCOMPARE(m.state().value("importGroup").toMap().value("done").toInt(),1);
        QVERIFY(m.state().value("groupOpeningFixed").toBool());QVERIFY(!visualItem(window->contentItem(),"openingSetup"));QCOMPARE(m.state().value("opening").toString(),"0.00");run(m,"commit");
        QCOMPARE(m.state().value("categories").toList().size(),2);QCOMPARE(m.state().value("committed").toString(),"10.00");run(m,"select_account",{{"id","3"}});QCOMPARE(m.state().value("committed").toString(),"-10.00");QCOMPARE(m.state().value("newTransactions").toInt(),0);
        run(m,"close");run(m,"open",{{"path",path}});QCOMPARE(m.state().value("categories").toList().size(),2);run(m,"select_account",{{"id","2"}});QCOMPARE(m.state().value("committed").toString(),"10.00");
        run(m,"select_account",{{"id","1"}});QFile duplicateFile(file);QVERIFY(duplicateFile.open(QIODevice::ReadOnly));auto duplicateBytes=duplicateFile.readAll();duplicateFile.close();duplicateBytes.replace("Synthetic wallet","Abort wallet");duplicateBytes.replace("Synthetic card","Abort card");run(m,"import",{{"path",fixture(dir.path(),duplicateBytes)},{"profile","DMY"}});run(m,"map_import",{{"mappings",mappings}});group=m.state().value("importGroup").toMap();
        endUndoSession(m);
        QVERIFY(QMetaObject::invokeMethod(window->findChild<QObject*>("discardImport"),"triggered"));auto* discard=root->findChild<QObject*>("discardImportDialog");QVERIFY(discard);QTRY_VERIFY(discard->property("visible").toBool());QVERIFY(QMetaObject::invokeMethod(discard,"accepted"));QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));QCOMPARE(m.state().value("accountId").toString(),"4");QCOMPARE(m.state().value("accounts").toList().size(),5);QCOMPARE(m.state().value("nextAccountId").toString(),"6");
    }
    void unknownAmountRepair() {
        QTemporaryDir dir;const auto path=dir.path()+"/document";ImportModel m(storage::document_gateway());create(m,path);
        run(m,"opening",{{"date","2026-01-01"},{"amount","100.00"}});
        const auto file=fixture(dir.path(),"!Type:Cash\nD1/1/2026\nTbad\nLFood/Family\n^\n");
        run(m,"import",{{"path",file},{"profile","DMY"}});
        QVERIFY(selected(m).value("repair").toBool());QCOMPARE(selected(m).value("original").toString(),"Unavailable");
        QVERIFY(selected(m).value("sourceClasses").toString().contains("Family"));
        const auto sourcePart=selected(m).value("draft").toMap().value("splits").toList()[0].toMap();QCOMPARE(sourcePart.value("categoryDisplay").toString(),"Unmapped: Food");QCOMPARE(sourcePart.value("sourceOrdinal").toInt(),0);QCOMPARE(sourcePart.value("categoryOwner").toString(),"source");
        if(m.state().value("rulesSupported").toBool())run(m,"rules_prefill",{{"kind","memo"},{"allocation",0}});
        auto edit=selected(m).value("draft").toMap();QVERIFY(edit.value("total").toString().isEmpty());edit["total"]="-10.00";
        auto splits=edit.value("splits").toList();QCOMPARE(splits.size(),1);auto allocation=splits[0].toMap();QVERIFY(allocation.value("amount").toString().isEmpty());allocation["amount"]="-10.00";splits[0]=allocation;edit["splits"]=splits;
        run(m,"save",edit);
        QCOMPARE(selected(m).value("draft").toMap().value("splits").toList()[0].toMap().value("categoryOwner").toString(),QString("source"));
        run(m,"commit",{},false);run(m,"decide");run(m,"commit");
        QCOMPARE(m.state().value("committed").toString(),"90.00");run(m,"close");run(m,"open",{{"path",path}});QCOMPARE(m.state().value("committed").toString(),"90.00");
    }
    void durableWorkflow() {
        QTemporaryDir dir;const auto path=dir.path()+"/document";
        QFile walkthrough(QString::fromUtf8(ISPENTIT_REVIEW_FIXTURE));QVERIFY(walkthrough.open(QIODevice::ReadOnly));
        const auto source=fixture(dir.path(),walkthrough.readAll());
        ImportModel m(storage::document_gateway());create(m,path);
        run(m,"opening",{{"date","2026-08-01"},{"amount","100.00"}});
        run(m,"import",{{"path",source},{"profile","DMY"}});
        QCOMPARE(m.state().value("committed").toString(),"100.00");QCOMPARE(m.state().value("projected").toString(),"120.69");
        QCOMPARE(selected(m).value("draft").toMap().value("date").toString(),"2026-08-10");
        auto edit=selected(m).value("draft").toMap(); edit["total"]="-30.00";
        run(m,"save",edit,false);QCOMPARE(m.state().value("projected").toString(),"120.69");
        auto splits=edit.value("splits").toList();auto second=splits[1].toMap();second["amount"]="-29.86";splits[1]=second;edit["splits"]=splits;
        run(m,"save",edit);QCOMPARE(m.state().value("projected").toString(),"120.00");
        const auto batch=selected(m).value("batch");
        run(m,"close");QCOMPARE(m.rowCount(),0);QVERIFY(selected(m).isEmpty());
        QVERIFY(QFile::copy(path,dir.path()+"/backup"));
        run(m,"open",{{"path",path}});QCOMPARE(m.state().value("projected").toString(),"120.00");
        run(m,"inspect",{{"batch",batch},{"ordinal",0}});QCOMPARE(selected(m).value("original").toString(),"-29.31");
        run(m,"commit");QCOMPARE(m.state().value("committed").toString(),"120.00");QCOMPARE(m.state().value("newTransactions").toInt(),0);
        QVERIFY(m.state().value("receipt").toMap().value("summary").toString().contains("2 new transactions"));

        QVERIFY(m.state().value("frozen").toBool());
        run(m,"opening",{{"date","2026-08-01"},{"amount","200.00"}},false);
        QCOMPARE(m.state().value("committed").toString(),"120.00");
        run(m,"close");run(m,"open",{{"path",path}});
        QCOMPARE(m.state().value("newTransactions").toInt(),0);
        run(m,"import",{{"path",source},{"profile","DMY"}});QCOMPARE(selected(m).value("decision").toInt(),2);
        run(m,"commit");QCOMPARE(m.state().value("committed").toString(),"120.00");
        QCOMPARE(m.state().value("newTransactions").toInt(),0);
        QVERIFY(m.state().value("importOutcome").toString().contains("2 already present"));
        run(m,"query",{{"filter","Synthetic transit"},{"sort",1},{"descending",true},{"projected",false}});
        QCOMPARE(m.rowCount(),1);QCOMPARE(m.state().value("withdrawals").toString(),"-30.00");
        QCOMPARE(m.state().value("deposits").toString(),"0.00");
        QCOMPARE(m.data(m.index(0),Qt::UserRole).toMap().value("balance").toString(),"70.00");
        run(m,"close");run(m,"open",{{"path",dir.path()+"/backup"}});QCOMPARE(m.state().value("committed").toString(),"100.00");QCOMPARE(m.state().value("projected").toString(),"120.00");
        run(m,"close");QVERIFY(QFile::copy(dir.path()+"/backup",dir.path()+"/restored"));
        run(m,"open",{{"path",dir.path()+"/restored"}});
        QCOMPARE(m.state().value("projected").toString(),"120.00");
        run(m,"commit");QCOMPARE(m.state().value("committed").toString(),"120.00");
    }
    void splitMemoBeforeCategory() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());const auto path=dir.path()+"/doc";create(m,path);
        run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-01-02\nT-10\nPSynthetic\nEFirst\nSFood\n$-12\nSRefund\nESecond\n$2\n^\n")},{"profile","DMY"}});
        QVERIFY(!m.state().value("pending").toMap().value("blocked").toBool());
        const auto splits=selected(m).value("draft").toMap().value("splits").toList();QCOMPARE(splits.size(),2);
        QCOMPARE(splits[0].toMap().value("memo").toString(),"First");QCOMPARE(splits[1].toMap().value("memo").toString(),"Second");
        run(m,"commit");QCOMPARE(m.state().value("committed").toString(),"-10.00");
        run(m,"close");run(m,"open",{{"path",path}});QCOMPARE(m.state().value("committed").toString(),"-10.00");
    }
    void structuralDiagnostics() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());create(m,dir.path()+"/doc");
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-01-01\nT-10\nPSecretSynthetic\rT999\nSSecretCategory\n^\n")},{"profile","DMY"}});
        const auto diagnostic=m.state().value("pending").toMap().value("diagnostics").toString();
        QVERIFY(diagnostic.contains("source lines 2–6"));
        QVERIFY(diagnostic.contains("error at line 6"));
        QVERIFY(diagnostic.contains("missing its amount"));
        QVERIFY(!diagnostic.contains("Secret") && !diagnostic.contains("999"));
        run(m,"commit");QCOMPARE(m.state().value("committed").toString(),"0.00");QVERIFY(m.state().value("importFailures").toInt()>0);
        endUndoSession(m);run(m,"discard",{{"token",m.state().value("rollback").toMap().value("token")}});
    }
    void reviewRepeatedPayeeInLedger() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        m.holdLaunch();
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        const auto path=dir.path()+"/doc";create(m,path);
        const QByteArray raw="D2026-09-27\nT-10.38\nPTEST SHOP\nTEST SHOP\nTEST SHOP\n^\n";
        run(m,"import",{{"path",fixture(dir.path(),raw)},{"profile","DMY"}});
        QCOMPARE(m.state().value("balance").toString(),"-10.38");
        QCOMPARE(m.state().value("newTransactions").toInt(),1);
        QCOMPARE(m.state().value("importFailures").toInt(),0);
        const auto batch=selected(m).value("batch");QVERIFY(!batch.toString().isEmpty());
        run(m,"review_load");
        QCOMPARE(m.state().value("reviewQuestions").toList().size(),1);
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));
        QTRY_VERIFY(visualItem(window->contentItem(),"reviewPayeeInspect"));
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewPayeeInspect"),"clicked"));
        QTRY_VERIFY(!m.busy());QCOMPARE(window->property("currentPage").toString(),"ledger");
        QVERIFY(!window->property("editorClosed").toBool());
        auto* payee=window->findChild<QObject*>("durablePayee");QVERIFY(payee);
        QCOMPARE(payee->property("text").toString(),"TEST SHOP");
        QVERIFY(!payee->property("readOnly").toBool());
        QTRY_VERIFY(window->findChild<QObject*>("transactionImportWarning")->property("visible").toBool());
        const auto ledgerWarning=[&](const QVariant& sourceBatch){
            return m.rowRecord(m.occurrenceIndex(sourceBatch.toString(),0)).value("importWarning").toString();
        };
        const auto editorWarning=[&]{return selected(m).value("importWarning").toString();};
        const QString warning="Repeated payee text. Used the first line.";
        QCOMPARE(ledgerWarning(batch),warning);
        auto edit=selected(m).value("draft").toMap();edit["memo"]="Purchase";
        run(m,"save",edit);
        QCOMPARE(m.state().value("reviewCount").toInt(),1);
        QCOMPARE(ledgerWarning(batch),warning);
        QCOMPARE(editorWarning(),warning);

        QVERIFY(payee->setProperty("text","Edited shop"));
        QVERIFY(QMetaObject::invokeMethod(payee,"textEdited"));
        QVERIFY(QMetaObject::invokeMethod(payee,"accepted"));
        QTRY_VERIFY(!m.busy());QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("reviewCount").toInt(),0);
        QVERIFY(ledgerWarning(batch).isEmpty());
        QVERIFY(editorWarning().isEmpty());
        QTRY_VERIFY(!window->findChild<QObject*>("transactionImportWarning")->property("visible").toBool());
        QCOMPARE(m.state().value("newTransactions").toInt(),1);
        QCOMPARE(m.state().value("committed").toString(),"0.00");
        QCOMPARE(m.state().value("balance").toString(),"-10.38");
        QCOMPARE(selected(m).value("source").toString().trimmed(),QString::fromUtf8(raw).trimmed());

        run(m,"undo_action",m.state().value("actionUndo").toMap());
        QCOMPARE(m.state().value("reviewCount").toInt(),1);
        QCOMPARE(ledgerWarning(batch),warning);
        QCOMPARE(editorWarning(),warning);
        QCOMPARE(m.state().value("newTransactions").toInt(),1);
        QCOMPARE(selected(m).value("draft").toMap().value("payee").toString(),"TEST SHOP");
        run(m,"redo_action",m.state().value("actionRedo").toMap());
        QCOMPARE(m.state().value("reviewCount").toInt(),0);
        QVERIFY(ledgerWarning(batch).isEmpty());
        QVERIFY(editorWarning().isEmpty());
        QCOMPARE(m.state().value("newTransactions").toInt(),1);

        run(m,"close");run(m,"open",{{"path",path}});run(m,"review_load");
        QCOMPARE(m.state().value("reviewCount").toInt(),0);
        QCOMPARE(m.state().value("newTransactions").toInt(),1);
        run(m,"inspect",{{"batch",batch},{"ordinal",0}});
        QVERIFY(ledgerWarning(batch).isEmpty());
        QVERIFY(editorWarning().isEmpty());

        const QByteArray secondRaw="D2026-09-28\nT-2.00\nPTEST STORE\nTEST STORE\n^\n";
        run(m,"import",{{"path",fixture(dir.path(),secondRaw)},{"profile","DMY"}});
        const auto secondBatch=selected(m).value("batch");
        QVERIFY(!secondBatch.toString().isEmpty() && secondBatch!=batch);
        QCOMPARE(m.state().value("reviewCount").toInt(),1);
        QCOMPARE(ledgerWarning(secondBatch),warning);
        QCOMPARE(editorWarning(),warning);

        QVERIFY(QMetaObject::invokeMethod(window,"requestCommit"));
        QTRY_VERIFY(!m.busy());QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("committed").toString(),"-12.38");
        QCOMPARE(m.state().value("reviewCount").toInt(),0);
        QVERIFY(ledgerWarning(secondBatch).isEmpty());
        QVERIFY(editorWarning().isEmpty());

        run(m,"undo_action",m.state().value("actionUndo").toMap());
        QCOMPARE(m.state().value("reviewCount").toInt(),1);
        QCOMPARE(ledgerWarning(secondBatch),warning);
        QCOMPARE(editorWarning(),warning);
        QVERIFY(ledgerWarning(batch).isEmpty());
        run(m,"redo_action",m.state().value("actionRedo").toMap());
        QCOMPARE(m.state().value("committed").toString(),"-12.38");
        QVERIFY(ledgerWarning(secondBatch).isEmpty());
        QVERIFY(editorWarning().isEmpty());

        run(m,"close");run(m,"open",{{"path",path}});run(m,"inspect",{{"batch",batch},{"ordinal",0}});
        QCOMPARE(selected(m).value("draft").toMap().value("payee").toString(),"Edited shop");
        QVERIFY(editorWarning().isEmpty());
        QCOMPARE(selected(m).value("source").toString().trimmed(),QString::fromUtf8(raw).trimmed());
        run(m,"inspect",{{"batch",secondBatch},{"ordinal",0}});
        QVERIFY(ledgerWarning(secondBatch).isEmpty());
        QVERIFY(editorWarning().isEmpty());
        QCOMPARE(selected(m).value("source").toString().trimmed(),QString::fromUtf8(secondRaw).trimmed());
        QCOMPARE(m.state().value("reviewCount").toInt(),0);
    }
    void reviewUnsupportedRecordShowsSource() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        m.holdLaunch();
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));create(m,dir.path()+"/doc");
        const QByteArray raw="D2026-09-27\nT-10.38\nPTEST SHOP\nTEXT DIFFERS\n^\n";
        run(m,"import",{{"path",fixture(dir.path(),raw)},{"profile","DMY"}});
        QCOMPARE(m.state().value("balance").toString(),"0.00");
        QCOMPARE(m.state().value("importFailures").toInt(),1);
        run(m,"review_load");
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));
        QTRY_VERIFY(visualItem(window->contentItem(),"reviewIssue_source"));
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewIssue_source"),"clicked"));
        QTRY_VERIFY(!m.busy());QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(window->property("currentPage").toString(),"review");
        auto* popup=window->findChild<QObject*>("reviewSourceDialog");QVERIFY(popup);
        QTRY_VERIFY(popup->property("visible").toBool());
        QCOMPARE(m.state().value("reviewSource").toString().trimmed(),QString::fromUtf8(raw).trimmed());
        QVERIFY(!window->findChild<QObject*>("transactionEditor")->property("visible").toBool());
    }
    void reviewActionsResumeAndChooseCategories() {
        QTemporaryDir dir;auto gateway=std::make_unique<OutcomeGateway>();auto* seam=gateway.get();
        ImportModel m(std::move(gateway));m.holdLaunch();
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));create(m,dir.path()+"/doc");
        const QByteArray raw="!Account\nNImported account\nTBank\n^\n!Type:Bank\nD2026-09-27\nT-10.38\nLExample food\n^\n";
        run(m,"import",{{"path",fixture(dir.path(),raw)},{"profile","DMY"}});
        seam->groupFaultAction="resume";seam->fault=OutcomeGateway::before;
        // Expose the captured state before ordinary failure cleanup discards it.
        seam->retainInterruptedImportForReview=true;
        const QVariantMap mapping{{"source",0},{"create",true},{"useReportedOpening",false},{"currency","CAD"},{"date","2026-01-01"}};
        run(m,"map_import",{{"mappings",QVariantList{mapping}}},false);
        seam->retainInterruptedImportForReview=false;
        QVERIFY(m.state().value("active").toBool());
        run(m,"select_account",{{"id","1"}});
        run(m,"review_load");
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));
        QTRY_VERIFY(visualItem(window->contentItem(),"reviewIssue_resume"));
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewIssue_resume"),"clicked"));
        QTRY_COMPARE(m.state().value("importCategoryDecisions").toList().size(),1);
        QCOMPARE(m.state().value("accountId").toString(),"2");
        QCOMPARE(m.state().value("balance").toString(),"-10.38");
        auto* categories=window->findChild<QObject*>("importCategories");QVERIFY(categories);
        QTRY_VERIFY(categories->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(categories,"close"));
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));
        QTRY_VERIFY(visualItem(window->contentItem(),"reviewIssue_categories"));
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewIssue_categories"),"clicked"));
        QTRY_VERIFY(categories->property("visible").toBool());
        auto* choose=window->findChild<QObject*>("uncategorizedImport");QVERIFY(choose);
        QVERIFY(QMetaObject::invokeMethod(choose,"clicked"));
        QTRY_VERIFY(m.state().value("importCategoryDecisions").toList().isEmpty());
        QCOMPARE(window->property("currentPage").toString(),"review");
    }
    void recordRepair() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());create(m,dir.path()+"/doc");
        run(m,"opening",{{"date","2026-01-01"},{"amount","100.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"D31/02/2026\nT-10\nPDate repair\n^\nD1/3/2026\nT-20\nSFood\n$-19\n^\n")},{"profile","DMY"}});
        QVERIFY(selected(m).value("repair").toBool());QVERIFY(selected(m).value("editable").toBool());
        for(const auto& field:selected(m).value("sourceFields").toList())
            QVERIFY(field.toMap().value("field").toString()!="date");
        auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));QTest::qWait(100);
        run(m,"review_load");
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewNavigation"),"clicked"));
        QTRY_VERIFY(visualItem(window->contentItem(),"reviewIssue_repair"));
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"reviewIssue_repair"),"clicked"));
        QTRY_VERIFY(!m.busy());QCOMPARE(window->property("currentPage").toString(),"ledger");
        QTRY_VERIFY(window->findChild<QObject*>("durableDate")->property("visible").toBool());
        if(qEnvironmentVariableIsSet("ISPENTIT_REPAIR_SCREENSHOT")) QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_REPAIR_SCREENSHOT")));
        auto edit=selected(m).value("draft").toMap();edit["date"]="2026-02-28";
        run(m,"save",edit);QVERIFY(!selected(m).value("repair").toBool());
        QVERIFY(QMetaObject::invokeMethod(window,"restoreImportedValues"));
        QCOMPARE(window->findChild<QObject*>("durableDate")->property("text").toString(),QString());
        QVERIFY(QMetaObject::invokeMethod(window,"saveEditor"));QTRY_VERIFY(!m.busy());QVERIFY(!m.error().isEmpty());
        QCOMPARE(selected(m).value("draft").toMap().value("date").toString(),"2026-02-28");
        QVERIFY(QMetaObject::invokeMethod(window,"loadEditor"));
        QVERIFY(!selected(m).value("diagnostic").toString().isEmpty());
        auto* include=window->findChild<QObject*>("includeSeparate");QVERIFY(include);
        QTRY_VERIFY(include->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(include,"clicked"));
        QTRY_VERIFY(!m.busy());QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QVERIFY(!m.state().value("projectionAvailable").toBool());
        const auto batch=selected(m).value("batch");run(m,"inspect",{{"batch",batch},{"ordinal",1}});
        QVERIFY(selected(m).value("repair").toBool());edit=selected(m).value("draft").toMap();
        run(m,"save",edit,false);QVERIFY(selected(m).value("repair").toBool());
        auto splits=edit.value("splits").toList();auto split=splits[0].toMap();split["amount"]="-20.00";splits[0]=split;edit["splits"]=splits;
        run(m,"save",edit);QVERIFY(!m.state().value("projectionAvailable").toBool());
        run(m,"commit",{},false);run(m,"decide");QCOMPARE(m.state().value("projected").toString(),"70.00");
        run(m,"close");run(m,"open",{{"path",dir.path()+"/doc"}});
        run(m,"inspect",{{"batch",batch},{"ordinal",1}});QVERIFY(!selected(m).value("diagnostic").toString().isEmpty());
        QVERIFY(selected(m).value("source").toString().contains("$-19"));
        run(m,"commit");QCOMPARE(m.state().value("committed").toString(),"70.00");
    }
    void errorsAndIsolation() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        const auto path=dir.path()+"/protected";
        run(m,"create",{{"path",path},{"protected",true},{"password","test-password"},{"confirmation","different"},{"name","Synthetic"},{"currency","CAD"}},false);
        QVERIFY(!QFile::exists(path));
        run(m,"create",{{"path",path},{"protected",true},{"password","test-password"},{"confirmation","test-password"},{"name","Synthetic"},{"currency","CAD"}});
        run(m,"close");run(m,"open",{{"path",path}},false);QVERIFY(m.state().value("unlockRequired").toBool());
        run(m,"unlock",{{"path",path},{"password","wrong"}},false);QVERIFY(m.state().value("unlockRequired").toBool());
        run(m,"unlock",{{"path",path},{"password","test-password"}});
        ImportModel other(storage::document_gateway());run(other,"open",{{"path",path}},false);QVERIFY(!other.state().value("unlockRequired").toBool());
        run(m,"close");run(m,"open",{{"path",dir.path()+"/missing"}},false);QVERIFY(!m.state().value("unlockRequired").toBool());QVERIFY(!QFile::exists(dir.path()+"/missing"));
        create(m,dir.path()+"/new");QCOMPARE(m.state().value("committed").toString(),"0.00");QVERIFY(selected(m).isEmpty());
        const auto invalid=fixture(dir.path(),"D1/1/2026\nT1\nL[Other\n^\n");m.command("import",{{"path",invalid},{"profile","DMY"},{"account",m.state().value("accountId")}});QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY(m.error().isEmpty());
        for(const auto& item:m.state().value("importCategoryDecisions").toList())run(m,"resolve_import_categories",{{"source",item.toMap().value("source")},{"selected",QVariantList{}}});
        QVERIFY(!m.state().value("projectionAvailable").toBool());
        QCOMPARE(m.rowCount(),1);QCOMPARE(m.rowRecord(0).value("payee").toString(),QString("Opening Balance"));
        QCOMPARE(m.state().value("balance").toString(),QString("0.00"));run(m,"commit");QVERIFY(m.state().value("importFailures").toInt()>0);
        QVERIFY(!selected(m).value("diagnostic").toString().isEmpty());endUndoSession(m);run(m,"discard",{{"token",m.state().value("rollback").toMap().value("token")}});QCOMPARE(m.state().value("committed").toString(),"0.00");
        run(m,"import",{{"path",fixture(dir.path(),QByteArray(1,static_cast<char>(0xff)))},{"profile","DMY"}});
        QVERIFY(selected(m).value("source").toString().contains("Original bytes"));QVERIFY(!selected(m).contains("draft"));endUndoSession(m);run(m,"discard",{{"token",m.state().value("rollback").toMap().value("token")}});
        QFile oversized(dir.path()+"/oversized.qif");QVERIFY(oversized.open(QIODevice::WriteOnly));QVERIFY(oversized.resize(static_cast<qint64>(qif::max_file)+1));oversized.close();
        run(m,"import",{{"path",oversized.fileName()},{"profile","DMY"}},false);QVERIFY(!m.state().contains("pending"));
    }
    void openingRedoReportsRuleHistoryFailure() {
        QTemporaryDir dir;
        const auto path=dir.path()+"/doc";
        ImportModel model(storage::document_gateway());
        create(model,path);
        if(!model.state().value("rulesSupported").toBool())QSKIP("Rules storage required");
        const QVariantMap opening{{"date","2026-01-01"},{"amount","25.00"}};
        run(model,"correct_opening",opening);
        QCOMPARE(model.state().value("opening").toString(),QString("25.00"));
        run(model,"history");
        run(model,"undo_action",model.state().value("actionUndo").toMap());
        const auto redo=model.state().value("actionRedo").toMap();
        QVERIFY(!redo.isEmpty());
        run(model,"redo_action",redo);
        QCOMPARE(model.state().value("opening").toString(),QString("25.00"));
        if(model.diagnosticsEnabled()){
            const auto saved=diagnostics::Collector::instance().snapshot().latest;
            QCOMPARE(saved.action,diagnostics::Action::redo_action);
            QCOMPARE(saved.persistence,diagnostics::Persistence::confirmed_saved);
        }
        run(model,"undo_action",model.state().value("actionUndo").toMap());
        const auto pending=model.state().value("actionRedo").toMap();
        const auto previousOpening=model.state().value("opening");
        const auto previousUndo=model.state().value("actionUndo");

        // Disturb only the ruleset head in this isolated, synthetic document.
        sqlite3* raw=nullptr;
        const auto filename=QFileInfo(path).canonicalFilePath().toUtf8();
        const auto opened=sqlite3_open_v2(filename.constData(),&raw,SQLITE_OPEN_READWRITE,nullptr);
        std::unique_ptr<sqlite3,decltype(&sqlite3_close)> db(raw,sqlite3_close);
        QCOMPARE(opened,SQLITE_OK);
        QCOMPARE(sqlite3_key(db.get(),storage::public_document_key.data(),static_cast<int>(storage::public_document_key.size())),SQLITE_OK);
        QCOMPARE(sqlite3_exec(db.get(),"UPDATE rule_state SET revision=revision+1",nullptr,nullptr,nullptr),SQLITE_OK);
        db.reset();

        auto& collector=diagnostics::Collector::instance();
        for(int attempt=0;attempt<2;++attempt){
            const auto cursor=collector.snapshot().sequence;
            run(model,"redo_action",pending,false);
            QCOMPARE(model.error(),QString("iSpentIt couldn’t redo the opening balance change because it couldn’t verify the file’s rule history. The Undo is still in effect."));
            QCOMPARE(model.state().value("opening"),previousOpening);
            QCOMPARE(model.state().value("actionUndo"),previousUndo);
            QCOMPARE(model.state().value("actionRedo").toMap(),pending);
            QVERIFY(model.state().value("active").toBool());
            if(model.diagnosticsEnabled()){
                const auto observed=collector.snapshot(cursor);
                QCOMPARE(observed.latest.action,diagnostics::Action::redo_action);
                QCOMPARE(observed.latest.result,diagnostics::Result::failed);
                QCOMPARE(observed.latest.persistence,diagnostics::Persistence::confirmed_unchanged);
                QCOMPARE(observed.latest.error,diagnostics::Code::rule_history_heads);
                QVERIFY(collector.json().find("\"error\":\"rule_history_heads\"")!=std::string::npos);
                bool found=false;
                for(std::size_t index=0;index<observed.event_count;++index){
                    const auto& event=observed.events[index];
                    if(event.operation==observed.latest.id && event.kind==diagnostics::EventKind::verification_failed
                        && event.code==diagnostics::Code::rule_history_heads && event.failed)found=true;
                }
                QVERIFY(found);
            }
        }
    }
    void publicRecoveryAndSeparation() {
        QTemporaryDir dir;auto g=storage::document_gateway();const auto path=(dir.path()+"/public").toStdString();
        g->create(path,false,"","Synthetic",Currency("CAD"),"2026-10-25");g->repository().opening(0,"2026-10-25",Money(123,Currency("CAD")));
        g->close();QVERIFY(QFile::copy(dir.path()+"/public",dir.path()+"/portable"));g.reset();QSettings().clear();
        // Independent SQLCipher C interface: no application factory/store or Settings.
        sqlite3* raw=nullptr;
        const auto copy=QFileInfo(dir.path()+"/portable").canonicalFilePath().toUtf8();
        QCOMPARE(sqlite3_open_v2(copy.constData(),&raw,SQLITE_OPEN_READWRITE,nullptr),SQLITE_OK);
        QCOMPARE(sqlite3_key(raw,storage::public_document_key.data(),static_cast<int>(storage::public_document_key.size())),SQLITE_OK);
        QCOMPARE(sqlite3_exec(raw,"PRAGMA cipher_compatibility=4",nullptr,nullptr,nullptr),SQLITE_OK);
        sqlite3_stmt* query=nullptr;QCOMPARE(sqlite3_prepare_v2(raw,"SELECT opening FROM account",-1,&query,nullptr),SQLITE_OK);
        QCOMPARE(sqlite3_step(query),SQLITE_ROW);QCOMPARE(sqlite3_column_int64(query,0),123);sqlite3_finalize(query);
        QCOMPARE(sqlite3_exec(raw,"PRAGMA user_version=99",nullptr,nullptr,nullptr),SQLITE_OK);QCOMPARE(sqlite3_close(raw),SQLITE_OK);
        ImportModel unsupported(storage::document_gateway());run(unsupported,"open",{{"path",dir.path()+"/portable"}},false);
        QVERIFY(!unsupported.state().value("unlockRequired").toBool());QVERIFY(unsupported.error().contains("This dataset format is not supported"));
        g=storage::document_gateway();
        const auto protectedPath=(dir.path()+"/protected").toStdString();
        QVERIFY_THROWS_EXCEPTION(std::invalid_argument,g->create(protectedPath,true,storage::public_document_key,"Synthetic",Currency("CAD"),"2026-10-25"));
        g->create(protectedPath,true,"synthetic-protected-password","Synthetic",Currency("CAD"),"2026-10-25");g->close();
        QVERIFY_THROWS_EXCEPTION(app::UnlockRequired,g->open((dir.path()+"/protected").toStdString(),{}));
        g->open((dir.path()+"/protected").toStdString(),std::string("synthetic-protected-password"));g->close();
    }
    void newestFirstQifKeepsPostingBalancesWhenDateSortFlips() {
        QTemporaryDir dir;
        ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("workflow",&m);
        engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
        QVERIFY(window);
        const auto path=dir.path()+"/doc";
        create(m,path);
        run(m,"opening",{{"date","2026-01-01"},{"amount","100.00"}});
        run(m,"import",{{"path",fixture(dir.path(),
            "!Type:Bank\n"
            "D2026-01-03\nT7.25\nPNewest deposit\n^\n"
            "D2026-01-03\nT23.50\nPEarlier deposit\n^\n"
            "D2026-01-02\nT-10.00\nPPrevious withdrawal\n^\n")}});

        const auto verifyRow=[&](int index,const char* payee,const char* balance) {
            const auto row=m.rowRecord(index);
            QCOMPARE(row.value("payee").toString(),QString::fromLatin1(payee));
            QCOMPARE(row.value("balance").toString(),QString::fromLatin1(balance));
        };
        const auto verifyLedger=[&](bool descending) {
            QCOMPARE(m.state().value("sort").toInt(),0);
            QCOMPARE(m.state().value("descending").toBool(),descending);
            QCOMPARE(m.rowCount(),4);
            verifyRow(descending?0:3,"Newest deposit","120.75");
            verifyRow(descending?1:2,"Earlier deposit","113.50");
            verifyRow(descending?2:1,"Previous withdrawal","90.00");
            verifyRow(descending?3:0,"Opening Balance","100.00");
            QCOMPARE(m.state().value("balance").toString(),QString("120.75"));
        };
        const auto checkBothDirections=[&] {
            run(m,"query",{{"sort",0},{"descending",true}});
            verifyLedger(true);
            QQuickItem* dateHeader=nullptr;
            QTRY_VERIFY(dateHeader=visualItem(window->contentItem(),"ledgerColumn_0"));
            QVERIFY(QMetaObject::invokeMethod(dateHeader,"clicked"));
            QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
            QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
            verifyLedger(false);
            QVERIFY(QMetaObject::invokeMethod(dateHeader,"clicked"));
            QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);
            QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
            verifyLedger(true);
        };
        checkBothDirections();
        run(m,"commit");
        verifyLedger(true);
        run(m,"close");
        run(m,"open",{{"path",path}});
        checkBothDirections();
        run(m,"close");
    }
    void cachedViewsRemainCurrent() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());create(m,dir.path()+"/one");
        run(m,"opening",{{"date","2026-01-01"},{"amount","100.00"}});
        const auto file=fixture(dir.path(),"D2/1/2026\nT-10\nPFirst\nLFood\n^\nD3/1/2026\nT20\nPSecond\nLIncome\n^\n");
        run(m,"import",{{"path",file},{"profile","DMY"}});
        const auto batch=selected(m).value("batch");
        for(int i=0;i<3;++i) {
            run(m,"query",{{"projected",false}});QCOMPARE(m.rowCount(),3);
            QCOMPARE(m.state().value("deposits").toString(),"120.00");
            QCOMPARE(m.state().value("balance").toString(),"110.00");
            run(m,"query",{{"projected",true},{"filter","First"},{"sort",5},{"descending",true}});
            QCOMPARE(m.rowCount(),1);QCOMPARE(m.state().value("withdrawals").toString(),"-10.00");
            QCOMPARE(m.data(m.index(0),Qt::UserRole).toMap().value("balance").toString(),"90.00");
        }
        run(m,"opening",{{"date","2026-01-01"},{"amount","200.00"}});
        QCOMPARE(m.state().value("committed").toString(),"200.00");
        QCOMPARE(m.data(m.index(0),Qt::UserRole).toMap().value("balance").toString(),"190.00");
        auto edit=selected(m).value("draft").toMap();edit["total"]="-11.00";
        run(m,"save",edit,false);QCOMPARE(m.state().value("projected").toString(),"210.00");
        auto splits=edit.value("splits").toList();auto split=splits[0].toMap();split["amount"]="-11.00";splits[0]=split;edit["splits"]=splits;
        run(m,"save",edit);QCOMPARE(m.state().value("withdrawals").toString(),"-11.00");
        QCOMPARE(m.data(m.index(0),Qt::UserRole).toMap().value("balance").toString(),"189.00");
        run(m,"commit");QCOMPARE(m.state().value("committed").toString(),"209.00");
        QVERIFY(!selected(m).value("editable").toBool());
        QVERIFY(selected(m).value("candidates").toList().isEmpty());
        run(m,"query",{{"projected",false},{"filter","First"}});QCOMPARE(m.state().value("withdrawals").toString(),"-11.00");
        run(m,"import",{{"path",file},{"profile","DMY"}}); // Identical evidence is excluded.
        QCOMPARE(m.state().value("projected").toString(),"209.00");
        run(m,"decide");QCOMPARE(m.state().value("projected").toString(),"199.00");
        run(m,"query",{{"projected",true},{"filter","First"}});QCOMPARE(m.rowCount(),2);
        run(m,"decide",{{"duplicate",true},{"batch",batch},{"ordinal",0}});
        QCOMPARE(m.rowCount(),1);QCOMPARE(m.state().value("projected").toString(),"209.00");
        endUndoSession(m);run(m,"discard",{{"token",m.state().value("rollback").toMap().value("token")}});QCOMPARE(m.state().value("projected").toString(),"209.00");
        run(m,"close");create(m,dir.path()+"/two");
        QCOMPARE(m.rowCount(),1);QVERIFY(selected(m).isEmpty());QCOMPARE(m.state().value("committed").toString(),"0.00");
        run(m,"close");run(m,"open",{{"path",dir.path()+"/one"}});
        QCOMPARE(m.state().value("committed").toString(),"209.00");QCOMPARE(m.rowCount(),3);
    }
    void inlineRecycling() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        create(m,dir.path()+"/doc");
        QByteArray bytes;
        for(int i=0;i<80;++i) bytes+="D1/1/2026\nT-1\nPRow "+QByteArray::number(i)+"\n^\n";
        run(m,"import",{{"path",fixture(dir.path(),bytes)},{"profile","DMY"}});
        // This interaction fixture uses chronological row positions.
        run(m,"query",{{"sort",0},{"descending",false}});
        auto* ledger=root->findChild<QQuickItem*>("durableLedger");QVERIFY(ledger);
        auto* editor=root->findChild<QQuickItem*>("transactionEditor");QVERIFY(editor);
        auto* payee=root->findChild<QQuickItem*>("durablePayee");QVERIFY(payee);
        QVERIFY(QTest::qWaitForWindowExposed(window));QTRY_VERIFY(editor->property("inlineRow").toBool());
        payee->setProperty("text","Survives recycling");QVERIFY(QMetaObject::invokeMethod(payee,"textEdited"));
        ledger->setProperty("contentY",2000);QTest::qWait(100);
        ledger->setProperty("contentY",0);QTest::qWait(100);
        QCOMPARE(payee->property("text").toString(),"Survives recycling");QVERIFY(root->property("dirty").toBool());
        QVERIFY(QMetaObject::invokeMethod(root,"saveEditor"));QTRY_VERIFY(!m.busy());QVERIFY(m.error().isEmpty());
        QCOMPARE(selected(m).value("draft").toMap().value("payee").toString(),"Survives recycling");
        // Qt pointer dispatch on a visible ledger row opens that occurrence.
        run(m,"inspect",{{"batch",selected(m).value("batch")},{"ordinal",1}});
        QTest::qWait(100);QVERIFY(QMetaObject::invokeMethod(ledger,"positionViewAtBeginning"));QTest::qWait(100);
        const auto point=ledger->mapToScene(QPointF(100,17)).toPoint();
        QTest::mouseDClick(window,Qt::LeftButton,Qt::NoModifier,point);
        QTRY_VERIFY(!m.busy());QCOMPARE(selected(m).value("ordinal").toInt(),0);
    }
    void ledgerPageKeys() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        create(m,dir.path()+"/doc");
        QByteArray bytes;
        for(int i=0;i<60;++i) bytes+="D1/1/2026\nT-1\nPRow "+QByteArray::number(i)+"\n^\n";
        run(m,"import",{{"path",fixture(dir.path(),bytes)},{"profile","DMY"}});
        run(m,"query",{{"sort",0},{"descending",false}});
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto* ledger=root->findChild<QQuickItem*>("durableLedger");QVERIFY(ledger);
        QVERIFY(QMetaObject::invokeMethod(root,"selectLedgerRow",Q_ARG(QVariant,0),Q_ARG(QVariant,0)));
        QTRY_COMPARE(m.state().value("selectionIndex").toInt(),0);
        ledger->forceActiveFocus();QTRY_VERIFY(ledger->hasActiveFocus());
        const auto height=ledger->height();QVERIFY(height>34*3);
        const auto y0=ledger->property("contentY").toDouble();
        QTest::keyClick(window,Qt::Key_PageDown);QTRY_VERIFY(!m.busy());
        const auto first=m.state().value("selectionIndex").toInt();
        const auto y1=ledger->property("contentY").toDouble();
        QVERIFY(first>2);QVERIFY(first<m.rowCount()-1);QVERIFY(y1>y0+34);
        QTest::keyClick(window,Qt::Key_PageDown);QTRY_VERIFY(!m.busy());
        const auto second=m.state().value("selectionIndex").toInt();
        const auto y2=ledger->property("contentY").toDouble();
        QVERIFY(second>first);QVERIFY(y2>y1);
        QTest::keyClick(window,Qt::Key_PageUp);QTRY_VERIFY(!m.busy());
        QVERIFY(m.state().value("selectionIndex").toInt()<second);
        QVERIFY(ledger->property("contentY").toDouble()<y2);
        QTest::keyClick(window,Qt::Key_End);QTRY_VERIFY(!m.busy());
        QCOMPARE(m.state().value("selectionIndex").toInt(),m.rowCount()-1);
        QTest::keyClick(window,Qt::Key_PageDown);QTRY_VERIFY(!m.busy());
        QCOMPARE(m.state().value("selectionIndex").toInt(),m.rowCount()-1);
        QTest::keyClick(window,Qt::Key_Home);QTRY_VERIFY(!m.busy());
        QCOMPARE(m.state().value("selectionIndex").toInt(),0);
        QTest::keyClick(window,Qt::Key_PageUp);QTRY_VERIFY(!m.busy());
        QCOMPARE(m.state().value("selectionIndex").toInt(),0);
        ledger->setProperty("contentY",0);
        QTest::keyClick(window,Qt::Key_PageDown,Qt::ShiftModifier);QTRY_VERIFY(!m.busy());
        QVERIFY(m.state().value("selectionCount").toInt()>1);
        QVERIFY(m.state().value("selectionIndex").toInt()>0);
        QTest::keyClick(window,Qt::Key_Home);QTRY_VERIFY(!m.busy());
        QTest::keyClick(window,Qt::Key_Return);QTRY_VERIFY(!m.busy());
        auto* payee=root->findChild<QQuickItem*>("durablePayee");QVERIFY(payee);
        payee->forceActiveFocus();QTRY_VERIFY(payee->hasActiveFocus());
        const auto held=m.state().value("selectionIndex").toInt();
        const auto heldY=ledger->property("contentY").toDouble();
        QTest::keyClick(window,Qt::Key_PageDown);QTest::qWait(50);QTRY_VERIFY(!m.busy());
        QCOMPARE(m.state().value("selectionIndex").toInt(),held);
        QCOMPARE(ledger->property("contentY").toDouble(),heldY);
    }
    void accessibilityAndKeyboard() {
        QAccessible::setActive(true);
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        create(m,dir.path()+"/doc");run(m,"opening",{{"date","2025-12-31"},{"amount","0.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"D1/1/2026\nT-10\nPAccessible first\nSFood\n$-12\nSRefund\n$2\n^\nD2/1/2026\nT20\nPAccessible second\n^\n")},{"profile","DMY"}});
        // This interaction fixture uses chronological row positions.
        run(m,"query",{{"sort",0},{"descending",false}});
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto* ledger=root->findChild<QQuickItem*>("durableLedger");QVERIFY(ledger);
        auto* search=root->findChild<QQuickItem*>("ledgerSearch");QVERIFY(search);
        auto* payee=root->findChild<QQuickItem*>("durablePayee");QVERIFY(payee);
        auto* list=QAccessible::queryAccessibleInterface(ledger);QVERIFY(list);
        QCOMPARE(list->role(),QAccessible::List);QVERIFY(list->text(QAccessible::Name).startsWith("Transactions in"));
        auto* field=QAccessible::queryAccessibleInterface(payee);QVERIFY(field);
        QCOMPARE(field->role(),QAccessible::EditableText);QCOMPARE(field->text(QAccessible::Name),QString("Payee"));
        ledger->forceActiveFocus();QTRY_VERIFY(ledger->hasActiveFocus());
        QTest::keyClick(window,Qt::Key_End);QTRY_VERIFY(!m.busy());
        QCOMPARE(m.state().value("selectionIndex").toInt(),m.rowCount()-1);
        QTest::keyClick(window,Qt::Key_Home);QTRY_VERIFY(!m.busy());
        QTest::keyClick(window,Qt::Key_Down);QTRY_VERIFY(!m.busy());
        QTest::keyClick(window,Qt::Key_Down);QTRY_VERIFY(!m.busy());
        QTest::keyClick(window,Qt::Key_Return);QTRY_VERIFY(!m.busy());
        QCOMPARE(selected(m).value("ordinal").toInt(),1);
        QTRY_VERIFY(visualItem(window->contentItem(),"ledgerRow_2"));
        auto* row=QAccessible::queryAccessibleInterface(visualItem(window->contentItem(),"ledgerRow_2"));QVERIFY(row);
        QCOMPARE(row->role(),QAccessible::ListItem);QVERIFY(row->text(QAccessible::Name).contains("Accessible second"));QVERIFY(row->text(QAccessible::Name).contains("CAD"));QVERIFY(row->state().selected);
        payee->forceActiveFocus();QTest::keyClick(window,Qt::Key_Tab);
        auto* total=root->findChild<QQuickItem*>("durableTotal");QVERIFY(total);QTRY_VERIFY(total->hasActiveFocus());
        QTest::keyClick(window,Qt::Key_Backtab);QTRY_VERIFY(payee->hasActiveFocus());
        for(char c:QByteArray(" changed"))QTest::keyClick(window,c);QVERIFY(root->property("dirty").toBool());
        // Escape from a modal guard must retain the edit and return focus.
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("sidebarSettings"),"clicked"));
        auto* dialog=root->findChild<QObject*>("unsavedDialog");QVERIFY(dialog);QTRY_VERIFY(dialog->property("visible").toBool());
        auto* guardSave=root->findChild<QQuickItem*>("guardSave");QVERIFY(guardSave);
        QAccessibleInterface* guardAccessible=nullptr;
        QTRY_VERIFY(guardAccessible=QAccessible::queryAccessibleInterface(guardSave));
        QTRY_VERIFY(!guardAccessible->state().invisible);
        QTest::keyClick(window,Qt::Key_Escape);QTRY_VERIFY(!dialog->property("visible").toBool());QVERIFY(root->property("dirty").toBool());
        QTRY_VERIFY(payee->hasActiveFocus());
        QTRY_VERIFY(guardAccessible->state().invisible);
        QTest::keyClick(window,Qt::Key_Return);QTRY_VERIFY(!m.busy());QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));QVERIFY(!root->property("dirty").toBool());
        search->forceActiveFocus();for(char c:QByteArray("no-result"))QTest::keyClick(window,c);QTest::keyClick(window,Qt::Key_Return);QTRY_VERIFY(!m.busy());QCOMPARE(m.rowCount(),0);
        QTest::keyClick(window,Qt::Key_Escape);QTRY_VERIFY(!m.busy());QCOMPARE(m.rowCount(),3);QVERIFY(search->hasActiveFocus());
        if(qEnvironmentVariableIsSet("ISPENTIT_ACCESSIBILITY_HOLD"))QTest::qWait(240000);
    }
    void searchReturnNavigation() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        create(m,dir.path()+"/doc");
        QByteArray bytes;
        for(int i=0;i<80;++i) bytes+="D1/1/2026\nT-1\nPRow "+QByteArray::number(i)+"\n^\n";
        run(m,"import",{{"path",fixture(dir.path(),bytes)},{"profile","DMY"}});
        const auto batch=selected(m).value("batch");
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto* ledger=root->findChild<QQuickItem*>("durableLedger");QVERIFY(ledger);
        auto* search=root->findChild<QQuickItem*>("ledgerSearch");QVERIFY(search);
        auto click=[&](const char* name){return QMetaObject::invokeMethod(root->findChild<QObject*>(name),"clicked");};
        QTest::qWait(100);ledger->setProperty("contentY",1000);QTest::qWait(100);
        int beforeIndex=-1;
        QVERIFY(QMetaObject::invokeMethod(ledger,"indexAt",Q_RETURN_ARG(int,beforeIndex),Q_ARG(qreal,1),Q_ARG(qreal,ledger->property("contentY").toDouble()+1)));
        const auto beforeIdentity=m.rowIdentity(beforeIndex);
        search->setProperty("text","No matching transaction");QVERIFY(click("applyFilter"));QTRY_VERIFY(!m.busy());
        QCOMPARE(m.rowCount(),0);QCOMPARE(selected(m).value("ordinal").toInt(),0);
        QVERIFY(QMetaObject::invokeMethod(root,"query",Q_ARG(QVariant,QVariant(1)),Q_ARG(QVariant,QVariant(true))));QTRY_VERIFY(!m.busy());
        QCOMPARE(m.state().value("sort").toInt(),1);
        // Inspecting whole-file evidence must not count as choosing a search result.
        run(m,"evidence",{{"batch",batch}});
        QVERIFY(click("clearFilter"));QTRY_VERIFY(!m.busy());QTest::qWait(100);
        QCOMPARE(selected(m).value("ordinal").toInt(),0);QCOMPARE(m.rowCount(),81);
        QCOMPARE(m.state().value("sort").toInt(),0);QVERIFY(m.state().value("descending").toBool());
        int afterIndex=-1;
        QVERIFY(QMetaObject::invokeMethod(ledger,"indexAt",Q_RETURN_ARG(int,afterIndex),Q_ARG(qreal,1),Q_ARG(qreal,ledger->property("contentY").toDouble()+1)));
        QCOMPARE(m.rowIdentity(afterIndex),beforeIdentity);
        search->setProperty("text","Row 7");QVERIFY(click("applyFilter"));QTRY_VERIFY(!m.busy());
        run(m,"inspect",{{"batch",batch},{"ordinal", 70}});
        QVERIFY(click("clearFilter"));QTRY_VERIFY(!m.busy());QTest::qWait(100);
        QCOMPARE(selected(m).value("ordinal").toInt(),70);QCOMPARE(m.rowCount(),81);
        QVERIFY(m.selectedRowIndex()>=0);
        auto* editor=root->findChild<QQuickItem*>("transactionEditor");QVERIFY(editor);
        const auto editorTop=editor->mapToItem(ledger,QPointF(0,0)).y();
        QVERIFY(editorTop>=0 && editorTop<ledger->height());
        QCOMPARE(m.rowIdentity(m.selectedRowIndex()).value("ordinal").toInt(),70);
        QCOMPARE(m.occurrenceIndex(batch.toString(),70),m.selectedRowIndex());
        QVERIFY(m.rowIdentity(-1).isEmpty());QCOMPARE(m.occurrenceIndex("missing",0),-1);
        // A dirty edit must resolve before clearing a filter.
        search->setProperty("text","Row 7");QVERIFY(click("applyFilter"));QTRY_VERIFY(!m.busy());
        auto* payee=root->findChild<QQuickItem*>("durablePayee");QVERIFY(payee);
        payee->setProperty("text","Unsaved search edit");QVERIFY(QMetaObject::invokeMethod(payee,"textEdited"));
        QVERIFY(click("clearFilter"));auto* dialog=root->findChild<QObject*>("unsavedDialog");QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("visible").toBool());QVERIFY(click("guardStay"));
        QCOMPARE(search->property("text").toString(),"Row 7");QVERIFY(root->property("dirty").toBool());
        auto* total=root->findChild<QQuickItem*>("durableTotal");QVERIFY(total);
        total->setProperty("text","bad");QVERIFY(QMetaObject::invokeMethod(total,"textEdited"));
        QVERIFY(click("clearFilter"));QVERIFY(click("guardSave"));QTRY_VERIFY(!m.busy());QVERIFY(!root->property("splitEditMessage").toString().isEmpty());
        QCOMPARE(search->property("text").toString(),"Row 7");QVERIFY(root->property("dirty").toBool());
        QVERIFY(click("clearFilter"));QVERIFY(click("guardDiscard"));QTRY_VERIFY(!m.busy());
        QCOMPARE(search->property("text").toString(),"");QVERIFY(!root->property("dirty").toBool());
        QCOMPARE(selected(m).value("draft").toMap().value("payee").toString(),"Row 70");
        search->setProperty("text","Row 7");QVERIFY(click("applyFilter"));QTRY_VERIFY(!m.busy());
        payee->setProperty("text","Saved on search return");QVERIFY(QMetaObject::invokeMethod(payee,"textEdited"));
        QVERIFY(click("clearFilter"));QVERIFY(click("guardSave"));QTRY_VERIFY(!m.busy());
        QTRY_COMPARE(search->property("text").toString(),"");QVERIFY(!root->property("dirty").toBool());
        QCOMPARE(selected(m).value("draft").toMap().value("payee").toString(),"Saved on search return");
        search->setProperty("text","Row 7");QVERIFY(click("applyFilter"));QTRY_VERIFY(!m.busy());
        run(m,"close");create(m,dir.path()+"/other");
        QVERIFY(root->property("searchReturn").isNull());QCOMPARE(search->property("text").toString(),"");
    }
    void splitLineOpensEditor() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        create(m,dir.path()+"/doc");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2/1/2026\nT-10\nPCorner\nSGroceries\nEMilk\n$-6\nSHousehold\nESoap\n$-4\n^\nD3/1/2026\nT-1\nPOther\n^\n")},{"profile","DMY"}});
        run(m,"query",{{"sort",0},{"descending",false}});
        const auto batch=selected(m).value("batch").toString();
        const auto splitRow=m.occurrenceIndex(batch,0),otherRow=m.occurrenceIndex(batch,1);
        QCOMPARE(splitRow,1);QCOMPARE(otherRow,2);
        root->setProperty("editorClosed",true);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto* ledger=root->findChild<QQuickItem*>("durableLedger");QVERIFY(ledger);
        QVERIFY(QMetaObject::invokeMethod(ledger,"positionViewAtBeginning"));
        auto* toggle=visualItem(window->contentItem(),"splitToggle_0");QTRY_VERIFY(toggle);
        QVERIFY(QMetaObject::invokeMethod(toggle,"clicked"));
        QTRY_VERIFY(visualItem(window->contentItem(),"splitPreview_0")->property("height").toReal()>0);
        QVERIFY(root->property("editorClosed").toBool());
        const auto memoName=QString("ledgerSplitMemo_%1_0").arg(splitRow);
        const auto point=[&](const QString& name){auto* item=visualItem(window->contentItem(),name);return item->mapToScene(QPointF(item->width()/2,item->height()/2)).toPoint();};
        QTRY_VERIFY(visualItem(window->contentItem(),memoName));
        run(m,"select",{{"row",otherRow}});QCOMPARE(m.state().value("selectionIndex").toInt(),otherRow);
        QVERIFY(!root->property("dirty").toBool());
        QTest::mouseClick(window,Qt::LeftButton,Qt::ShiftModifier,point(memoName));
        QTRY_COMPARE(m.state().value("selectionCount").toInt(),2);
        QCOMPARE(m.state().value("selectionIndex").toInt(),splitRow);QVERIFY(root->property("editorClosed").toBool());
        QTest::mouseClick(window,Qt::LeftButton,Qt::ControlModifier,point(memoName));
        QTRY_COMPARE(m.state().value("selectionCount").toInt(),1);
        QVERIFY(root->property("editorClosed").toBool());
        const auto keys=m.state().value("selectionKeys").toMap();
        QVERIFY2(keys.contains(batch+":1") && !keys.contains(batch+":0"), qPrintable(keys.keys().join(",")));
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,point(memoName));
        QTRY_COMPARE(m.state().value("selectionIndex").toInt(),splitRow);
        QCOMPARE(m.state().value("selectionCount").toInt(),1);
        QTest::mouseDClick(window,Qt::LeftButton,Qt::NoModifier,point(memoName));
        QTRY_VERIFY(!m.busy());QTRY_VERIFY(!root->property("editorClosed").toBool());
        QTRY_VERIFY(root->findChild<QQuickItem*>("transactionEditor")->property("inlineRow").toBool());
        QCOMPARE(selected(m).value("ordinal").toInt(),0);
        QCOMPARE(selected(m).value("draft").toMap().value("payee").toString(),QString("Corner"));
        root->setProperty("editorClosed",true);
        QTRY_VERIFY(visualItem(window->contentItem(),"ledgerSplitHeader_0"));
        QTest::mouseDClick(window,Qt::LeftButton,Qt::NoModifier,point("ledgerSplitHeader_0"));
        QTRY_VERIFY(!m.busy());QTRY_VERIFY(!root->property("editorClosed").toBool());
        QCOMPARE(selected(m).value("ordinal").toInt(),0);
        root->setProperty("editorClosed",true);
        QTest::mouseClick(window,Qt::RightButton,Qt::NoModifier,point(memoName));
        QTRY_VERIFY(root->findChild<QObject*>("ledgerContext")->property("visible").toBool());
        QVERIFY(root->property("editorClosed").toBool());
    }
    void readOnlySplitViews() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        create(m,dir.path()+"/doc");
        QByteArray bytes;
        for(int i=0;i<80;++i) bytes+="D1/1/2026\nT-10\nPRow "+QByteArray::number(i)+"\nSExpense\nECharge\n$-12\nSRefund\nEAdjustment\n$2\n^\n";
        run(m,"import",{{"path",fixture(dir.path(),bytes)},{"profile","DMY"}});
        // This interaction fixture uses chronological row positions.
        run(m,"query",{{"sort",0},{"descending",false}});
        const auto batch=selected(m).value("batch");
        QVERIFY(QTest::qWaitForWindowExposed(window));
        // Keep the editor offscreen so several other split rows are visible.
        run(m,"inspect",{{"batch",batch},{"ordinal",79}});
        auto* ledger=root->findChild<QQuickItem*>("durableLedger");QVERIFY(ledger);
        auto* payee=root->findChild<QQuickItem*>("durablePayee");QVERIFY(payee);
        payee->setProperty("text","Unsaved editor");QVERIFY(QMetaObject::invokeMethod(payee,"textEdited"));
        QTest::qWait(100);QVERIFY(QMetaObject::invokeMethod(ledger,"positionViewAtBeginning"));QTest::qWait(100);
        auto item=[&](const QString& name){return visualItem(window->contentItem(),name);};
        QTRY_VERIFY(item("splitToggle_0"));
        auto* toggle=item("splitToggle_0");
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,toggle->mapToScene(QPointF(toggle->width()/2,17)).toPoint());
        QTRY_VERIFY(item("splitPreview_0") && item("splitPreview_0")->height()>0);
        QTRY_VERIFY(item("splitToggle_1"));
        QVERIFY(QMetaObject::invokeMethod(item("splitToggle_1"),"clicked"));
        QTRY_VERIFY(item("splitPreview_1") && item("splitPreview_1")->height()>0);
        if(qEnvironmentVariableIsSet("ISPENTIT_SPLITS_SCREENSHOT")) QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_SPLITS_SCREENSHOT")));
        QCOMPARE(selected(m).value("ordinal").toInt(),79);
        QCOMPARE(payee->property("text").toString(),"Unsaved editor");QVERIFY(root->property("dirty").toBool());
        QCOMPARE(m.state().value("projected").toString(),"-800.00");
        const auto splits=m.data(m.index(0,0),Qt::UserRole).toMap().value("splits").toList();
        QCOMPARE(splits[0].toMap().value("amount").toString(),"-12.00");
        QCOMPARE(splits[1].toMap().value("amount").toString(),"2.00");
        ledger->setProperty("contentY",2000);QTest::qWait(100);
        QTest::qWait(100);QVERIFY(QMetaObject::invokeMethod(ledger,"positionViewAtBeginning"));QTest::qWait(100);
        QTRY_VERIFY(item("splitPreview_0") && item("splitPreview_0")->height()>0);
        run(m,"query",{{"projected",true},{"filter","\"Row 0\""},{"sort",1},{"descending",true}});
        QTRY_VERIFY(item("splitPreview_0") && item("splitPreview_0")->height()>0);
        QCOMPARE(payee->property("text").toString(),"Unsaved editor");
        run(m,"query",{{"projected",true},{"filter","\"Row 1\""}});
        QTRY_VERIFY(item("splitPreview_1") && item("splitPreview_1")->height()>0);
        QVERIFY(QMetaObject::invokeMethod(item("splitToggle_1"),"clicked"));
        QTRY_COMPARE(item("splitPreview_1")->height(),0);
        // Closing clears view-only identities, including when the next dataset uses the same ordinals.
        run(m,"close");create(m,dir.path()+"/other");
        run(m,"query",{{"sort",0},{"descending",false}});
        run(m,"import",{{"path",fixture(dir.path(),bytes)},{"profile","DMY"}});
        run(m,"inspect",{{"batch",selected(m).value("batch")},{"ordinal",79}});
        QTest::qWait(100);QVERIFY(QMetaObject::invokeMethod(ledger,"positionViewAtBeginning"));QTest::qWait(100);
        QTRY_VERIFY(item("splitPreview_0"));QCOMPARE(item("splitPreview_0")->height(),0);
    }
    void inlineSourceRestore() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        create(m,dir.path()+"/doc");
        run(m,"opening",{{"date","2026-01-01"},{"amount","100.00"}});
        const QByteArray bytes="D2/1/2026\nT-10\nPOriginal\nMSource memo\nSFood\n$-10\n^\nD3/1/2026\nT20\nPSecond\n^\n";
        run(m,"import",{{"path",fixture(dir.path(),bytes)},{"profile","DMY"}});
        const auto batch=selected(m).value("batch");
        const auto evidence=selected(m).value("source");
        auto* editor=root->findChild<QQuickItem*>("transactionEditor");QVERIFY(editor);
        auto* payee=root->findChild<QQuickItem*>("durablePayee");QVERIFY(payee);
        auto* total=root->findChild<QQuickItem*>("durableTotal");QVERIFY(total);
        auto* ledger=root->findChild<QQuickItem*>("durableLedger");QVERIFY(ledger);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QTRY_VERIFY(editor->property("inlineRow").toBool());
        QCOMPARE(m.selectedRowIndex(),1); // Opening balance precedes the import.
        auto edit=selected(m).value("draft").toMap();edit["payee"]="Corrected";edit["total"]="-11.00";
        auto splits=edit.value("splits").toList();auto split=splits[0].toMap();split["amount"]="-11.00";splits[0]=split;auto extra=split;extra["allocationId"]="";extra["amount"]="0.00";splits.push_back(extra);edit["splits"]=splits;
        run(m,"save",edit);QCOMPARE(selected(m).value("draft").toMap().value("splits").toList().size(),2);
        auto* toggle=root->findChild<QQuickItem*>("sourceToggle");QVERIFY(toggle);
        auto* scroll=root->findChild<QObject*>("editorScroll");QVERIFY(scroll);
        auto* flick=qvariant_cast<QObject*>(scroll->property("contentItem"));QVERIFY(flick);
        flick->setProperty("contentY",toggle->y());QTest::qWait(100);
        auto* indicator=qvariant_cast<QQuickItem*>(toggle->property("indicator"));QVERIFY(indicator);
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,indicator->mapToScene(QPointF(indicator->width()/2,indicator->height()/2)).toPoint());
        QTRY_VERIFY(toggle->property("checked").toBool());
        auto* restore=visualItem(window->contentItem(),"restoreImportedValues");QVERIFY(restore);
        QTRY_VERIFY(restore->isVisible());
        QVERIFY(restore->mapToItem(qobject_cast<QQuickItem*>(scroll),QPointF(restore->width(),0)).x()<=qobject_cast<QQuickItem*>(scroll)->width()-24);
        QVERIFY(!visualItem(window->contentItem(),"copySource_payee_-1"));
        QVERIFY(QMetaObject::invokeMethod(restore,"clicked"));
        QCOMPARE(payee->property("text").toString(),"Original");QVERIFY(root->property("dirty").toBool());
        QCOMPARE(total->property("text").toString(),"-10.00");
        QCOMPARE(selected(m).value("draft").toMap().value("payee").toString(),"Corrected");
        QTest::keyClick(window,Qt::Key_Escape);
        QCOMPARE(payee->property("text").toString(),"Corrected");QVERIFY(!root->property("dirty").toBool());
        QVERIFY(QMetaObject::invokeMethod(restore,"clicked"));
        QTest::keyClick(window,Qt::Key_Return);QTRY_VERIFY(!m.busy());QVERIFY(m.error().isEmpty());
        QCOMPARE(selected(m).value("draft").toMap().value("splits").toList().size(),1);
        QCOMPARE(selected(m).value("source"),evidence);
        QCOMPARE(selected(m).value("draft").toMap().value("total").toString(),"-10.00");
        // Identity follows sorting; filtering the row out retains an accessible editor.
        run(m,"query",{{"sort",1},{"descending",true},{"projected",true}});
        QTRY_VERIFY(editor->property("inlineRow").toBool());
        QCOMPARE(m.data(m.index(m.selectedRowIndex()),Qt::UserRole).toMap().value("ordinal").toInt(),0);
        run(m,"query",{{"filter","Second"},{"projected",true}});
        QCOMPARE(m.selectedRowIndex(),-1);QTRY_VERIFY(!editor->property("inlineRow").toBool());
        QCOMPARE(editor->parentItem()->objectName(),"reviewPanel");
        run(m,"query",{{"projected",true}});QTRY_VERIFY(editor->property("inlineRow").toBool());
        // A failed navigation save cannot switch to another occurrence.
        total->setProperty("text","bad");QVERIFY(QMetaObject::invokeMethod(total,"textEdited"));
        QVERIFY(QMetaObject::invokeMethod(root,"inspectRecord",Q_ARG(QVariant,batch),Q_ARG(QVariant,QVariant(1))));
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("guardSave"),"clicked"));
        QTRY_VERIFY(!m.busy());QVERIFY(!root->property("splitEditMessage").toString().isEmpty());QCOMPARE(selected(m).value("ordinal").toInt(),0);
        QVERIFY(root->property("dirty").toBool());
        QVERIFY(QMetaObject::invokeMethod(root,"inspectRecord",Q_ARG(QVariant,batch),Q_ARG(QVariant,QVariant(1))));
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("guardDiscard"),"clicked"));
        QTRY_VERIFY(!m.busy());QCOMPARE(selected(m).value("ordinal").toInt(),1);
        QCOMPARE(payee->property("text").toString(),"Second");
        run(m,"close");run(m,"open",{{"path",dir.path()+"/doc"}});
        run(m,"inspect",{{"batch",batch},{"ordinal",0}});
        QCOMPARE(selected(m).value("source"),evidence);
        QCOMPARE(selected(m).value("draft").toMap().value("payee").toString(),"Original");
        run(m,"commit");QVERIFY(!selected(m).value("editable").toBool());
        toggle->setProperty("checked",true);
        QTRY_VERIFY(visualItem(window->contentItem(),"restoreImportedValues"));
        QVERIFY(visualItem(window->contentItem(),"restoreImportedValues")->property("enabled").toBool());
        flick->setProperty("contentY",toggle->y());QTest::qWait(100);
        if(qEnvironmentVariableIsSet("ISPENTIT_INLINE_SCREENSHOT")) QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_INLINE_SCREENSHOT")));
    }
    void qmlEditorNavigation() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        create(m,dir.path()+"/doc");
        run(m,"import",{{"path",fixture(dir.path(),"D1/1/2026\nT-1\nPSynthetic\n^\n")},{"profile","DMY"}});
        QVERIFY(root->property("selected").toMap().contains("draft"));
        auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto* payee=root->findChild<QQuickItem*>("durablePayee");QVERIFY(payee);
        payee->setProperty("text","Edited through QML");QVERIFY(QMetaObject::invokeMethod(payee,"textEdited"));
        QVERIFY(root->property("dirty").toBool());
        QVERIFY(!window->close());QVERIFY(window->isVisible());QVERIFY(m.state().value("active").toBool());
        auto* dialog=root->findChild<QObject*>("unsavedDialog");QVERIFY(dialog);QTRY_VERIFY(dialog->property("visible").toBool());
        auto* stay=root->findChild<QObject*>("guardStay");QVERIFY(stay);QVERIFY(QMetaObject::invokeMethod(stay,"clicked"));
        QVERIFY(root->property("dirty").toBool());QVERIFY(!dialog->property("visible").toBool());
        auto* total=root->findChild<QQuickItem*>("durableTotal");QVERIFY(total);total->setProperty("text","invalid");QVERIFY(QMetaObject::invokeMethod(total,"textEdited"));
        QVERIFY(!window->close());auto* save=root->findChild<QObject*>("guardSave");QVERIFY(save);QVERIFY(QMetaObject::invokeMethod(save,"clicked"));
        QTRY_VERIFY(!m.busy());QVERIFY(!root->property("splitEditMessage").toString().isEmpty());QVERIFY(root->property("dirty").toBool());QVERIFY(m.state().value("active").toBool());
        total->setProperty("text","-1.00");QVERIFY(QMetaObject::invokeMethod(total,"textEdited"));
        QVERIFY(QMetaObject::invokeMethod(root,"saveEditor"));
        QTRY_VERIFY(!m.busy());QVERIFY(m.error().isEmpty());QVERIFY(!root->property("dirty").toBool());
        QCOMPARE(selected(m).value("draft").toMap().value("payee").toString(),"Edited through QML");
        QTest::qWait(100);
        const auto image=window->grabWindow();QVERIFY(!image.isNull());
        if(qEnvironmentVariableIsSet("ISPENTIT_TEST_SCREENSHOT")) QVERIFY(image.save(qEnvironmentVariable("ISPENTIT_TEST_SCREENSHOT")));
        payee->setProperty("text","Discard me");QVERIFY(QMetaObject::invokeMethod(payee,"textEdited"));
        QVERIFY(!window->close());auto* discard=root->findChild<QObject*>("guardDiscard");QVERIFY(discard);QVERIFY(QMetaObject::invokeMethod(discard,"clicked"));
        QTRY_VERIFY(!m.busy());QTRY_VERIFY(root->findChild<QObject*>("quitCommitDialog")->property("visible").toBool());QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"quitCommitNo"),"clicked"));QTRY_VERIFY(!window->isVisible());QTRY_VERIFY(!m.busy() && !m.state().value("active").toBool());
        run(m,"open",{{"path",dir.path()+"/doc"}});
        const auto batch=m.state().value("pending").toMap().value("id");run(m,"inspect",{{"batch",batch},{"ordinal",0}});
        QCOMPARE(selected(m).value("draft").toMap().value("payee").toString(),"Edited through QML");
    }
    void accountDialogKeyboard_data() {
        QTest::addColumn<int>("key");
        QTest::newRow("return")<<int(Qt::Key_Return);
        QTest::newRow("keypad-enter")<<int(Qt::Key_Enter);
    }
    void accountDialogKeyboard() {
        QFETCH(int,key);
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        create(m,dir.path()+"/doc");QVERIFY(QTest::qWaitForWindowExposed(window));
        auto* dialog=root->findChild<QObject*>("renameAccountDialog");
        auto* field=root->findChild<QQuickItem*>("renameAccountName");QVERIFY(dialog && field);
        const auto original=m.state().value("name").toString();
        QVERIFY(QMetaObject::invokeMethod(dialog,"open"));
        QTRY_VERIFY(dialog->property("opened").toBool());field->setProperty("text","Canceled rename");field->forceActiveFocus();
        QTest::keyClick(window,Qt::Key_Escape);
        QTRY_VERIFY(!dialog->property("visible").toBool());QCOMPARE(m.state().value("name").toString(),original);
        QVERIFY(QMetaObject::invokeMethod(dialog,"open"));QTRY_VERIFY(dialog->property("opened").toBool());
        field->setProperty("text","Keyboard name");field->forceActiveFocus();
        QTest::keyClick(window,Qt::Key(key));
        QTRY_COMPARE(m.state().value("name").toString(),QString("Keyboard name"));
        QTRY_VERIFY(!m.busy());QVERIFY(m.error().isEmpty());QVERIFY(!dialog->property("visible").toBool());
        // The same command validation rejects a blank name submitted by keyboard.
        QVERIFY(QMetaObject::invokeMethod(dialog,"open"));QTRY_VERIFY(dialog->property("opened").toBool());
        field->setProperty("text"," ");field->forceActiveFocus();QTest::keyClick(window,Qt::Key(key));
        QTRY_VERIFY(!m.error().isEmpty());QCOMPARE(m.state().value("name").toString(),QString("Keyboard name"));
        auto* currency=root->findChild<QObject*>("currencyDialog");
        auto* search=root->findChild<QQuickItem*>("currencySearch");QVERIFY(currency && search);
        QVERIFY(QMetaObject::invokeMethod(currency,"open"));QTRY_VERIFY(currency->property("opened").toBool());
        search->setProperty("text","INVALID");search->forceActiveFocus();QTest::keyClick(window,Qt::Key(key));
        QVERIFY(currency->property("visible").toBool());QVERIFY(!m.busy());
        search->setProperty("text","JPY");QTest::keyClick(window,Qt::Key(key));
        QTRY_COMPARE(m.state().value("currency").toString(),QString("JPY"));QTRY_VERIFY(!m.busy());
        QVERIFY(m.error().isEmpty());QVERIFY(!currency->property("visible").toBool());
        run(m,"create_account",{{"id","2"},{"name","Opening keyboard test"},{"currency","JPY"},{"date","2026-01-01"}});
        run(m,"opening",{{"date","2026-01-01"},{"amount","0"}});
        auto* opening=root->findChild<QObject*>("correctOpeningDialog");
        auto* date=root->findChild<QQuickItem*>("correctOpeningDate");
        auto* amount=root->findChild<QQuickItem*>("correctOpeningAmount");QVERIFY(opening && date && amount);
        for(int i=1;i<=2;++i) {
            QVERIFY(QMetaObject::invokeMethod(opening,"open"));QTRY_VERIFY(opening->property("opened").toBool());
            date->setProperty("text","2026-01-01");amount->setProperty("text",QString::number(i));
            (i==1?date:amount)->forceActiveFocus();QTest::keyClick(window,Qt::Key(key));
            QTRY_COMPARE(m.state().value("opening").toString(),QString::number(i));
            QTRY_VERIFY(!m.busy());QVERIFY(m.error().isEmpty());QVERIFY(!opening->property("visible").toBool());
        }
    }

    void accountContextMenu() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        create(m,dir.path()+"/doc");
        run(m,"create_account",{{"id","2"},{"name","Second"},{"currency","CAD"},{"date","2026-01-01"}});
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto* menu=root->findChild<QObject*>("accountContextMenu");QVERIFY(menu);
        QQuickItem* first=nullptr;
        QTRY_VERIFY(first=visualItem(window->contentItem(),"accountNavigation_1"));
        auto* add=root->findChild<QQuickItem*>("newAccount");QVERIFY(add);
        QVERIFY(add->mapToScene(QPointF()).y()<first->mapToScene(QPointF()).y());
        root->setProperty("dirty",true);
        QTest::mouseClick(window,Qt::RightButton,Qt::NoModifier,first->mapToScene(QPointF(first->width()/2,first->height()/2)).toPoint());
        QTRY_VERIFY(root->findChild<QObject*>("unsavedDialog")->property("visible").toBool());
        QVERIFY(!menu->property("visible").toBool());
        QCOMPARE(m.state().value("accountId").toString(),QString("2"));
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("guardStay"),"clicked"));
        root->setProperty("dirty",false);
        QTest::mouseClick(window,Qt::RightButton,Qt::NoModifier,first->mapToScene(QPointF(first->width()/2,first->height()/2)).toPoint());
        QTRY_VERIFY(menu->property("visible").toBool());
        QCOMPARE(m.state().value("accountId").toString(),QString("1"));
        auto* rename=root->findChild<QObject*>("renameAccount");QVERIFY(rename);
        QVERIFY(QMetaObject::invokeMethod(rename,"triggered"));
        auto* dialog=root->findChild<QObject*>("renameAccountDialog");QVERIFY(dialog);
        QTRY_VERIFY(dialog->property("visible").toBool());
        root->findChild<QObject*>("renameAccountName")->setProperty("text","Renamed first");
        QVERIFY(QMetaObject::invokeMethod(menu,"close"));
        QVERIFY(QMetaObject::invokeMethod(dialog,"accepted"));
        QTRY_VERIFY(!m.busy());QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("name").toString(),QString("Renamed first"));
        QVERIFY(QMetaObject::invokeMethod(dialog,"close"));
        run(m,"select_account",{{"id","2"}});
        QCOMPARE(m.state().value("name").toString(),QString("Second"));
        // Existing empty-account deletion still permits removing the extra account,
        // while refusing to remove the only remaining account.
        run(m,"delete_account",{{"operation",m.newIdentity()}});
        QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(m.state().value("accounts").toList().size(),1);
        run(m,"delete_account",{{"operation",m.newIdentity()}},false);
        QCOMPARE(m.state().value("accounts").toList().size(),1);
        QVERIFY(!m.error().isEmpty());
        run(m,"archive_account",{{"operation",m.newIdentity()}});
        QQuickItem* archived=nullptr;
        QTRY_VERIFY(archived=visualItem(window->contentItem(),"archivedAccount_1"));
        QTest::mouseClick(window,Qt::RightButton,Qt::NoModifier,archived->mapToScene(QPointF(archived->width()/2,archived->height()/2)).toPoint());
        QTRY_VERIFY(menu->property("visible").toBool());
        QCOMPARE(m.state().value("accountId").toString(),QString("1"));
        QVERIFY(!root->findChild<QObject*>("archiveAccount")->property("visible").toBool());
        auto* reactivate=root->findChild<QObject*>("reactivateAccount");QVERIFY(reactivate->property("visible").toBool());
        auto* theme=root->findChild<QObject*>("applicationTheme");QVERIFY(theme);
        auto* importItem=root->findChild<QObject*>("accountImport");QVERIFY(importItem);QVERIFY(!importItem->property("enabled").toBool());
        auto* importText=importItem->property("contentItem").value<QObject*>();QVERIFY(importText);
        QCOMPARE(importText->property("color"),theme->property("disabled"));
        QVERIFY(importItem->setProperty("highlighted",true));
        auto* importBackground=importItem->property("background").value<QObject*>();QVERIFY(importBackground);
        QCOMPARE(importBackground->property("color").value<QColor>().alpha(),0);
        auto* reactivateText=reactivate->property("contentItem").value<QObject*>();QVERIFY(reactivateText);
        QCOMPARE(reactivateText->property("color"),theme->property("text"));
        if(qEnvironmentVariableIsSet("ISPENTIT_ACCOUNT_SCREENSHOT")){QTest::qWait(100);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_ACCOUNT_SCREENSHOT")));}
        QVERIFY(QMetaObject::invokeMethod(reactivate,"triggered"));
        QTRY_VERIFY(!m.busy());QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QVERIFY(!m.state().value("archived").toBool());
    }

    void selectionDoesNotFlash() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        create(m,dir.path()+"/doc");run(m,"opening",{{"date","2025-12-31"},{"amount","0.00"}});
        run(m,"import",{{"path",fixture(dir.path(),"D1/1/2026\nT-1\nPFirst\n^\nD2/1/2026\nT-2\nPSecond\n^\nD3/1/2026\nT-3\nPThird\n^\n")},{"profile","DMY"}});
        const auto batch=selected(m).value("batch").toString();run(m,"inspect",{{"batch",batch},{"ordinal",0}});
        QVERIFY(QTest::qWaitForWindowExposed(window));auto* editor=root->findChild<QQuickItem*>("transactionEditor");auto* payee=root->findChild<QQuickItem*>("durablePayee");QVERIFY(editor && payee);QTRY_VERIFY(editor->property("inlineRow").toBool());
        const auto parent=editor->parentItem();const auto text=payee->property("text");
        QSignalSpy enabled(editor,&QQuickItem::enabledChanged),resets(&m,&QAbstractItemModel::modelReset),changes(&m,&ImportModel::changed),completed(&m,&ImportModel::completed);
        std::vector<std::unique_ptr<QSignalSpy>> sidebar;
        for(const char* name:{"newAccount","importStatement","reviewNavigation","categoryNavigation","rulesNavigation","historyNavigation","sidebarSettings"}){
            auto* button=root->findChild<QQuickItem*>(name);QVERIFY(button);QVERIFY(button->isEnabled());sidebar.push_back(std::make_unique<QSignalSpy>(button,&QQuickItem::enabledChanged));
        }
        bool sawBusy=false;connect(&m,&ImportModel::changed,this,[&]{sawBusy|=m.busy();});
        const auto clickRow=[&](int ordinal){auto* row=visualItem(window->contentItem(),"ledgerRow_"+QString::number(m.occurrenceIndex(batch,ordinal)));if(!row)return false;QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,row->mapToScene(QPointF(100,17)).toPoint());return true;};
        QVERIFY(clickRow(0));QCOMPARE(changes.count(),0);QCOMPARE(completed.count(),0);
        QVERIFY(clickRow(1));QCOMPARE(m.state().value("selectionIndex").toInt(),m.occurrenceIndex(batch,1));QVERIFY(!sawBusy);QCOMPARE(completed.count(),1);
        QCOMPARE(selected(m).value("ordinal").toInt(),0);QCOMPARE(editor->parentItem(),parent);QCOMPARE(payee->property("text"),text);QCOMPARE(enabled.count(),0);QCOMPARE(resets.count(),0);
        for(const auto& spy:sidebar)QCOMPARE(spy->count(),0);
        const auto count=changes.count();QVERIFY(clickRow(1));QCOMPARE(changes.count(),count);QCOMPARE(completed.count(),1);
        // The synchronous choice must be the anchor for subsequent worker-based ranges.
        run(m,"select",{{"row",m.occurrenceIndex(batch,2)},{"range",true}});QCOMPARE(m.state().value("selectionCount").toInt(),2);
        run(m,"select",{{"row",m.occurrenceIndex(batch,2)}});QCOMPARE(m.state().value("selectionCount").toInt(),1);
        run(m,"select",{{"row",m.occurrenceIndex(batch,0)},{"range",true}});QCOMPARE(m.state().value("selectionCount").toInt(),3);
        run(m,"select",{{"row",m.occurrenceIndex(batch,0)}});
        // Repeated selection after entering a search still marks the chosen result.
        const auto beforeSearch=completed.count();run(m,"select",{{"row",m.occurrenceIndex(batch,0)},{"firstSearchSelection",true}});QCOMPARE(completed.count(),beforeSearch+1);
        enabled.clear();for(const auto& spy:sidebar)spy->clear();sawBusy=false;
        payee->setProperty("text","Accepted edit");QVERIFY(QMetaObject::invokeMethod(payee,"textEdited"));QVERIFY(QMetaObject::invokeMethod(root,"saveEditor"));
        QVERIFY(m.busy());QVERIFY(!editor->isEnabled());QVERIFY(!root->findChild<QQuickItem*>("sidebarSettings")->isEnabled());
        QTRY_VERIFY(!m.busy());QVERIFY(m.error().isEmpty());QVERIFY(sawBusy);QCOMPARE(enabled.count(),2);for(const auto& spy:sidebar)QCOMPARE(spy->count(),2);
        QCOMPARE(selected(m).value("draft").toMap().value("payee").toString(),"Accepted edit");
    }
    void repeatedSplitRestoreEnter_data() {
        QTest::addColumn<bool>("committed");
        QTest::newRow("new")<<false;
        QTest::newRow("committed")<<true;
    }
    void repeatedSplitRestoreEnter() {
        QFETCH(bool,committed);
        QAccessible::setActive(true);
        SplitAccessibilityTrace trace;
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        const auto path=dir.path()+"/doc";create(m,path);
        QByteArray bytes="D1/1/2026\nT-7.35\nPSynthetic split purchase\nMFixture memo\nS\nEFixture fee\n$-0.04\nS\nEFixture purchase\n$-7.31\n^\n";
        // Keep Review rebuilding while queued progress changes update the status label.
        for(int i=0;i<250;++i)bytes+="D2/1/2026\nT-2\nPFixture "+QByteArray::number(i)+"\n^\n";
        run(m,"import",{{"path",fixture(dir.path(),bytes)},{"profile","DMY"}});
        const auto batch=selected(m).value("batch");
        if(committed)run(m,"commit");
        run(m,"review_load");run(m,"inspect",{{"batch",batch},{"ordinal",0}});
        QVERIFY(QTest::qWaitForWindowExposed(window));
        const auto original=selected(m).value("source");
        auto item=[&](const QString& name){return visualItem(window->contentItem(),name);};
        auto* source=item("sourceToggle");QVERIFY(source);source->setProperty("checked",true);
        auto* phase=item("operationPhase");QVERIFY(phase);QSignalSpy updates(phase,phase->metaObject()->property(phase->metaObject()->indexOfProperty("text")).notifySignal());QVERIFY(updates.isValid());
        const auto splits=[&]{return selected(m).value("draft").toMap().value("splits").toList();};
        const auto waitSaved=[&]{QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));QVERIFY(!root->property("dirty").toBool());};
        const int cycles=qEnvironmentVariableIntValue("ISPENTIT_SPLIT_REPRO_CYCLES")>0?qMin(100,qEnvironmentVariableIntValue("ISPENTIT_SPLIT_REPRO_CYCLES")):12;
        for(int cycle=0;cycle<cycles;++cycle) {
            QVERIFY(QMetaObject::invokeMethod(item("addSplit"),"clicked"));
            QTRY_VERIFY(item("editSplitAmount_2"));QTest::qWait(100);auto* amount=item("editSplitAmount_2");
            amount->forceActiveFocus();QTRY_VERIFY(amount->hasActiveFocus());
            if(cycle==0){
                // A delayed restoration from the previous save must not steal
                // focus after the user has started this new split edit.
                root->setProperty("editFocus",QVariantMap{{"name","durableDate"},{"position",0}});
                QVERIFY(QMetaObject::invokeMethod(root,"restoreEditView"));
                QCoreApplication::processEvents();QCoreApplication::processEvents();
                QVERIFY(amount->hasActiveFocus());
            }
            QTest::keySequence(window,QKeySequence::SelectAll);QTest::keyClick(window,Qt::Key_Minus);QTest::keyClick(window,Qt::Key_1);QTest::keyClick(window,Qt::Key_Return);waitSaved();
            QCOMPARE(splits().size(),3);QCOMPARE(splits()[0].toMap().value("amount").toString(),QString("-0.04"));QCOMPARE(splits()[1].toMap().value("amount").toString(),QString("-6.31"));QCOMPARE(splits()[2].toMap().value("amount").toString(),QString("-1.00"));
            QCOMPARE(selected(m).value("draft").toMap().value("total").toString(),QString("-7.35"));
            if(cycle%3==0) {
                QVERIFY(QMetaObject::invokeMethod(root,"restoreImportedValues"));
                QTest::keyClick(window,Qt::Key_Return);waitSaved();
            } else if(cycle%3==1) {
                run(m,"undo_edit");
            } else {
                run(m,"select",{{"row",m.occurrenceIndex(batch.toString(),0)}});
                run(m,"restore_imported_selection",{{"account",m.state().value("accountId")},{"generation",m.state().value("ledgerEditGeneration")},{"selected",QVariantList{QVariantMap{{"batch",batch},{"ordinal",0}}}}});
            }
            QCOMPARE(splits().size(),2);QCOMPARE(splits()[0].toMap().value("amount").toString(),QString("-0.04"));QCOMPARE(splits()[1].toMap().value("amount").toString(),QString("-7.31"));
            QCOMPARE(selected(m).value("source"),original);
            if(cycle%4==3){run(m,"close");run(m,"open",{{"path",path}});run(m,"review_load");run(m,"inspect",{{"batch",batch},{"ordinal",0}});}
        }
        QVERIFY(updates.count()>cycles);
        qInfo()<<"Completed split/restore cycles:"<<cycles<<"status text changes:"<<updates.count();
        run(m,"close");run(m,"open",{{"path",path}});run(m,"inspect",{{"batch",batch},{"ordinal",0}});
        QCOMPARE(splits().size(),2);QCOMPARE(selected(m).value("source"),original);
    }
    void existingSplitRemainder() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        const auto path=dir.path()+"/doc";create(m,path);
        run(m,"import",{{"path",fixture(dir.path(),"D1/1/2026\nT-10.00\nPSynthetic purchase\nS\nEFee\n$-0.25\nS\nEPurchase\n$-9.75\n^\n")},{"profile","DMY"}});
        const auto batch=selected(m).value("batch");
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto item=[&](const QString& name){return visualItem(window->contentItem(),name);};
        auto saved=[&](int i){return selected(m).value("draft").toMap().value("splits").toList()[i].toMap().value("amount").toString();};
        auto type=[&](int i,const QString& value){auto* field=item("editSplitAmount_"+QString::number(i));QVERIFY(field);field->setProperty("text",value);QVERIFY(QMetaObject::invokeMethod(field,"textEdited"));};
        auto enter=[&]{QVERIFY(QMetaObject::invokeMethod(root,"saveEditor"));QTRY_VERIFY(!m.busy());QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));};
        QCOMPARE(root->property("automaticSplitIndex").toInt(),1);
        QVERIFY(item("splitRemainder_1")->isVisible());
        QVERIFY(QMetaObject::invokeMethod(item("addSplit"),"clicked"));QTRY_VERIFY(item("editSplitAmount_2"));
        type(2,"-8.00");enter();QCOMPARE(saved(0),"-0.25");QCOMPARE(saved(1),"-1.75");QCOMPARE(saved(2),"-8.00");
        const auto identity=selected(m).value("draft").toMap().value("remainderAllocation").toString();QVERIFY(!identity.isEmpty());
        run(m,"close");run(m,"open",{{"path",path}});run(m,"inspect",{{"batch",batch},{"ordinal",0}});
        QCOMPARE(root->property("automaticSplitIndex").toInt(),1); // Never jumps to the now larger manually entered split.
        run(m,"commit");type(0,"-0.50");enter();QCOMPARE(saved(1),"-1.50");
        QVERIFY(QMetaObject::invokeMethod(item("removeSplit_0"),"clicked"));enter();
        QCOMPARE(root->property("automaticSplitIndex").toInt(),0);QCOMPARE(saved(0),"-2.00");
        run(m,"undo_edit");QCOMPARE(root->property("automaticSplitIndex").toInt(),1);QCOMPARE(saved(0),"-0.50");
        type(1,"-1.00");enter();QVERIFY(root->property("dirty").toBool());QCOMPARE(saved(1),"-1.50");
        type(2,"-8.50");enter();QVERIFY(selected(m).value("draft").toMap().value("manualSplitAmounts").toBool());
        run(m,"close");run(m,"open",{{"path",path}});run(m,"inspect",{{"batch",batch},{"ordinal",0}});
        QCOMPARE(root->property("automaticSplitIndex").toInt(),-1);QCOMPARE(saved(1),"-1.00");
    }
    void removedInitialRemainder() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        create(m,dir.path()+"/doc");
        run(m,"import",{{"path",fixture(dir.path(),"D1/1/2026\nT-10\nPSynthetic removal\nS\n$-1\nS\n$-9\n^\n")},{"profile","DMY"}});
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto item=[&](const QString& name){return visualItem(window->contentItem(),name);};
        QCOMPARE(root->property("automaticSplitIndex").toInt(),1);
        QVERIFY(QMetaObject::invokeMethod(item("removeSplit_1"),"clicked"));
        QCOMPARE(root->property("automaticSplitIndex").toInt(),-1);QVERIFY(root->property("manualSplitAmounts").toBool());
        item("durableTotal")->setProperty("text","-1");QVERIFY(QMetaObject::invokeMethod(item("durableTotal"),"textEdited"));
        QVERIFY(QMetaObject::invokeMethod(root,"saveEditor"));QTRY_VERIFY(!m.busy());QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QVERIFY(selected(m).value("draft").toMap().value("manualSplitAmounts").toBool());
        QCOMPARE(selected(m).value("draft").toMap().value("splits").toList().size(),1);
        run(m,"undo_edit");QCOMPARE(root->property("automaticSplitIndex").toInt(),1);
    }
    void manualLinkFollowsAutoSetting() {
        for(const bool enabled:{false,true}){
            QTemporaryDir dir;ImportModel m(storage::document_gateway());create(m,dir.path()+"/doc");run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
            run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT-10\nPFirst\n^\nD2026-02-01\nT-10\nPSecond\n^\n")}});
            run(m,"create_account",{{"id","2"},{"name","Savings"},{"currency","CAD"},{"date","2026-01-01"}});run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
            run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT10\nPFirst incoming\n^\nD2026-02-01\nT10\nPSecond incoming\n^\n")}});
            run(m,"automatic_review_settings",{{"kind","link"},{"enabled",enabled}});
            QCOMPARE(m.state().value("reviewCount").toInt(),2);
            const auto q=m.state().value("reviewQuestions").toList().first().toMap();const auto rows=q.value("rows").toList();QCOMPARE(rows.size(),3);
            const QVariantMap args{{"question",q.value("key")},{"generation",m.state().value("reviewGeneration")},{"answer","link"},{"selected",QVariantList{rows[0],rows[1]}}};
            if(enabled){bool stopped=false,couldCancel=false;const auto connection=connect(&m,&ImportModel::changed,&m,[&]{if(!stopped && m.phase()=="Linking transfers, 2 of 2"){stopped=true;couldCancel=m.canCancel();m.requestCancel();}});run(m,"review_link_preview",args,false);disconnect(connection);QVERIFY(stopped && couldCancel);QCOMPARE(m.state().value("reviewCount").toInt(),2);}
            run(m,"review_link_preview",args);
            QCOMPARE(m.state().value("reviewCount").toInt(),enabled?0:1);
            QCOMPARE(m.state().value("reviewFeedback").toString().contains("1 additional pair"),enabled);
            run(m,"review_undo");QCOMPARE(m.state().value("reviewCount").toInt(),2);
            QVERIFY(m.state().value("canRedoAction").toBool());
            run(m,"redo_action",m.state().value("actionRedo").toMap());
            QCOMPARE(m.state().value("reviewCount").toInt(),enabled?0:1);
            run(m,"close");
        }
    }
    void automaticReviewSettings() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);window->show();
        const auto path=dir.path()+"/doc";
        {
            ObserveAutomaticReviewDefault observe;
            create(m,path);
            QVERIFY(m.state().value("autoMerge").toBool());QVERIFY(m.state().value("autoLink").toBool());
            window->setProperty("currentPage","settings");
            auto* merge=visualItem(window->contentItem(),"autoMergeReview");auto* link=visualItem(window->contentItem(),"autoLinkReview");auto* hidden=visualItem(window->contentItem(),"hiddenTransferSuggestions");
            QVERIFY(merge && link && hidden);QVERIFY(merge->property("checked").toBool());QVERIFY(link->property("checked").toBool());
            QVERIFY(merge->y()<link->y() && link->y()<hidden->y());
            run(m,"close");const auto copy=dir.path()+"/doc-copy";QVERIFY(QFile::copy(path,copy));
            run(m,"open",{{"path",copy}});
            QVERIFY(m.state().value("autoMerge").toBool());QVERIFY(m.state().value("autoLink").toBool());
            run(m,"close");run(m,"open",{{"path",path}});
            QVERIFY(m.state().value("autoMerge").toBool());QVERIFY(m.state().value("autoLink").toBool());
        }
        run(m,"automatic_review_settings",{{"kind","link"},{"enabled",false}});
        QVERIFY(m.state().value("autoMerge").toBool());QVERIFY(!m.state().value("autoLink").toBool());
        run(m,"automatic_review_settings",{{"kind","merge"},{"enabled",true}});
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-01-15\nT-10.00\nPOld\n^\n")}});
        run(m,"commit",{{"ignoreWarnings",true}});
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-01-15\nT-10.00\nPNew\n^\n")}});
        QCOMPARE(m.state().value("balance").toString(),QString("-10.00"));
        QCOMPARE(m.state().value("mergedRows").toMap().size(),1);
        window->setProperty("currentPage","ledger");window->setProperty("editorClosed",true);
        const auto key=m.state().value("mergedRows").toMap().firstKey();const auto colon=key.lastIndexOf(':');
        const auto row=m.occurrenceIndex(key.left(colon),key.mid(colon+1).toInt());QVERIFY(row>=0);
        QTRY_VERIFY(visualItem(window->contentItem(),"ledgerRow_"+QString::number(row)));
        QTRY_VERIFY(visualItem(window->contentItem(),"ledgerRow_"+QString::number(row))->property("mergedMark").toBool());
        QVERIFY(m.state().value("reviewQuestions").toList().isEmpty());
        QCOMPARE(m.state().value("newTransactions").toInt(),0);
        QVERIFY(window->setProperty("currentPage","review"));
        auto* review=visualItem(window->contentItem(),"reviewSheet");
        QVERIFY(review);
        auto* accept=visualItem(review,"commitImport");
        QVERIFY(accept && accept->isVisible());
        QTRY_COMPARE(qRound(accept->mapToItem(review,QPointF(accept->width(),0)).x()),qRound(review->width()));
        run(m,"close");run(m,"open",{{"path",path},{"password",""}});
        QVERIFY(m.state().value("autoMerge").toBool());QVERIFY(!m.state().value("autoLink").toBool());QCOMPARE(m.state().value("mergedRows").toMap().size(),1);
        run(m,"commit",{{"ignoreWarnings",true}});QVERIFY(m.state().value("mergedRows").toMap().isEmpty());
        run(m,"automatic_review_settings",{{"kind","link"},{"enabled",true}});
        run(m,"create_account",{{"id","2"},{"name","Visa"},{"currency","CAD"},{"date","2026-01-01"}});run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});run(m,"select_account",{{"id","1"}});
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-01-20\nT-25.00\nPPayment\nL[Visa]\n^\n")}});
        run(m,"select_account",{{"id","2"}});
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-01-20\nT25.00\nPReceipt\nL[Synthetic test]\n^\n")}});
        QCOMPARE(m.state().value("balance").toString(),QString("25.00"));QCOMPARE(m.state().value("linkedRows").toMap().size(),2);
        QVERIFY(m.state().value("newTransactions").toLongLong()>0);
    }
    void laterImportReopensProvisionalLink() {
        QTemporaryDir dir;
        ImportModel model(storage::document_gateway());
        create(model,dir.path()+"/doc");
        run(model,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(model,"automatic_review_settings",{{"kind","link"},{"enabled",true}});
        run(model,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT-10\nPPayment\n^\n")}});
        run(model,"create_account",{{"id","2"},{"name","B"},{"currency","CAD"},{"date","2026-01-01"}});
        run(model,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(model,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT10\nPUnrelated deposit\n^\n")}});
        const auto originalLink=model.state().value("linkedRows").toMap();
        QCOMPARE(originalLink.size(),2);
        run(model,"create_account",{{"id","3"},{"name","C"},{"currency","CAD"},{"date","2026-01-01"}});
        run(model,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        run(model,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT10\nPTransfer receipt\n^\n")}});
        QVERIFY(model.state().value("importFeedback").toString().contains("Choose the match in Review."));
        QVERIFY(model.state().value("linkedRows").toMap().isEmpty());
        const auto questions=model.state().value("reviewQuestions").toList();
        QCOMPARE(questions.size(),1);
        const auto question=questions.front().toMap();
        const auto rows=question.value("rows").toList();
        QCOMPARE(rows.size(),3);
        const auto account=[](const auto& row){return row.toMap().value("account").toString();};
        QCOMPARE(account(rows.front()),QString("1"));
        QVERIFY(account(rows[1])=="3" || account(rows[2])=="3");
        const auto chosen=account(rows[1])=="3"?rows[1]:rows[2];
        run(model,"review_link_preview",{{"question",question.value("key")},{"generation",model.state().value("reviewGeneration")},
            {"answer","link"},{"onlyThisPair",true},{"selected",QVariantList{rows.front(),chosen}}});
        QCOMPARE(model.state().value("reviewCount").toInt(),0);
        run(model,"undo_action",model.state().value("actionUndo").toMap());
        QCOMPARE(model.state().value("reviewCount").toInt(),1);
        run(model,"undo_action",model.state().value("actionUndo").toMap());
        run(model,"select_account",{{"id","2"}});
        QCOMPARE(model.state().value("linkedRows").toMap(),originalLink);
        QCOMPARE(model.state().value("reviewCount").toInt(),0);
    }
    void automaticReviewCancelStopsBeforeNextPair() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);window->show();
        const auto path=dir.path()+"/doc";create(m,path);
        run(m,"automatic_review_settings",{{"kind","merge"},{"enabled",true}});
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-01-15\nT-10.00\nPOld one\n^\nD2026-01-16\nT-25.00\nPOld two\n^\n")}});
        run(m,"commit",{{"ignoreWarnings",true}});
        bool sawMerge=false,couldCancel=false;
        QStringList phases;
        auto connection=connect(&m,&ImportModel::changed,&m,[&]{
            if(!m.phase().isEmpty())phases.push_back(m.phase());
            if(!sawMerge && m.phase().startsWith(QStringLiteral("Merging duplicate suggestions"))){couldCancel=m.canCancel();sawMerge=true;m.requestCancel();}
        });
        run(m,"import",{{"path",fixture(dir.path(),"!Type:Bank\nD2026-01-15\nT-10.00\nPNew one\n^\nD2026-01-16\nT-25.00\nPNew two\n^\n")}});
        disconnect(connection);
        QVERIFY2(sawMerge,qPrintable(phases.join(" | ")));QVERIFY(couldCancel);QVERIFY(m.error().isEmpty());
        QCOMPARE(m.state().value("balance").toString(),QString("-70.00"));
        QCOMPARE(m.state().value("mergedRows").toMap().size(),0);
        QVERIFY(m.state().value("importFeedback").toString().contains("Automatic matching was not saved"));
        QVERIFY(!m.state().value("reviewQuestions").toList().isEmpty());
        QVERIFY(m.state().value("active").toBool());
    }
    void amountFormatting() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());QVERIFY(window);window->show();
        const auto path=dir.path()+"/doc";create(m,path);
        QVERIFY(m.state().value("amountFormatting").toBool());
        QCOMPARE(m.state().value("amountStyle").toString(),"comma-dot");
        const auto definition=QString::fromStdString(Currency("CAD").definition_id());
        run(m,"correct_opening",{{"date","2025-12-31"},{"amount","16,782.00+1,876.00"}});
        QCOMPARE(m.state().value("opening").toString(),"18,658.00");
        QCOMPARE(m.rowRecord(0).value("balance").toString(),"18,658.00");
        run(m,"amount_format",{{"enabled",true},{"style","dot-comma"}});
        QCOMPARE(m.state().value("opening").toString(),"18.658,00");
        QCOMPARE(m.rowRecord(0).value("balance").toString(),"18.658,00");
        QCOMPARE(m.amountValue("1.000,25+2,75",definition).value("amount").toString(),"1.003,00");
        QVERIFY(!m.amountValue("1.23",definition).value("valid").toBool());
        auto result=m.splitAmounts("-10.000,00",{"ignored","-1.876,00"},true,definition,0);
        QVERIFY(result.value("balanced").toBool());
        QCOMPARE(result.value("amounts").toList()[0].toString(),"-8.124,00");
        run(m,"begin_manual");auto manual=selected(m).value("draft").toMap();
        manual["total"]="-1.000,00-3,00";auto splits=manual.value("splits").toList();auto split=splits[0].toMap();split["amount"]="-1003,00";splits[0]=split;manual["splits"]=splits;
        run(m,"save_manual",manual);
        QCOMPARE(selected(m).value("draft").toMap().value("total").toString(),"-1.003,00");
        QCOMPARE(m.state().value("balance").toString(),"17.655,00");run(m,"undo_manual");
        QCOMPARE(m.state().value("balance").toString(),"18.658,00");
        run(m,"correct_opening",{{"date","2025-12-31"},{"amount","18.658,00+1"}});
        QCOMPARE(m.state().value("opening").toString(),"18.659,00");
        run(m,"close");run(m,"open",{{"path",path}});
        QCOMPARE(m.state().value("amountStyle").toString(),"dot-comma");
        QCOMPARE(m.state().value("opening").toString(),"18.659,00");
        run(m,"amount_format",{{"enabled",false},{"style","dot-comma"}});
        QCOMPARE(m.state().value("opening").toString(),"18659.00");
        QCOMPARE(m.amountValue("1000.25+2.75",definition).value("amount").toString(),"1003.00");
        QVERIFY(!m.amountValue("1,000.25",definition).value("valid").toBool());
        run(m,"close");run(m,"open",{{"path",path}});
        QVERIFY(!m.state().value("amountFormatting").toBool());
        QCOMPARE(m.state().value("amountStyle").toString(),"dot-comma");
        run(m,"amount_format",{{"enabled",true},{"style","space-comma"}});
        QCOMPARE(m.state().value("opening").toString(),"18 659,00");
        QCOMPARE(m.amountValue("1 000,25 + 2,75",definition).value("amount").toString(),"1 003,00");
        QVERIFY(QMetaObject::invokeMethod(visualItem(window->contentItem(),"sidebarSettings"),"clicked"));
        QTRY_COMPARE(window->property("currentPage").toString(),"settings");
        auto* checkbox=visualItem(window->contentItem(),"amountFormatting");auto* style=visualItem(window->contentItem(),"amountFormatStyle");
        QVERIFY(checkbox);QVERIFY(style);QVERIFY(checkbox->property("checked").toBool());
        QCOMPARE(style->property("currentIndex").toInt(),2);
        if(qEnvironmentVariableIsSet("ISPENTIT_AMOUNT_CAPTURE")){QTest::qWait(150);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_AMOUNT_CAPTURE")));}
        checkbox->setProperty("checked",false);QVERIFY(QMetaObject::invokeMethod(checkbox,"toggled"));
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY(m.error().isEmpty());
        QVERIFY(!m.state().value("amountFormatting").toBool());QVERIFY(!style->property("enabled").toBool());
        checkbox->setProperty("checked",true);QVERIFY(QMetaObject::invokeMethod(checkbox,"toggled"));
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY(m.error().isEmpty());
        style->setProperty("currentIndex",0);QVERIFY(QMetaObject::invokeMethod(style,"activated",Q_ARG(int,0)));
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY(m.error().isEmpty());
        QCOMPARE(m.state().value("amountStyle").toString(),"comma-dot");
    }
    void amountExpressions() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        const auto path=dir.path()+"/doc";create(m,path);
        run(m,"opening",{{"date","2025-12-31"},{"amount","(10/3)*3"}});
        QCOMPARE(m.state().value("opening").toString(),"10.00");
        run(m,"correct_opening",{{"date","2025-12-31"},{"amount","-9.34+(12*0.25)"}});
        QCOMPARE(m.state().value("opening").toString(),"-6.34");
        run(m,"close");run(m,"open",{{"path",path}});
        QCOMPARE(m.state().value("opening").toString(),"-6.34");
        const auto definition=QString::fromStdString(Currency("CAD").definition_id());
        auto result=m.splitAmounts("-10*2",{"ignored","-9.34+(12*0.25)"},true,definition,0);
        QVERIFY(result.value("valid").toBool());QVERIFY(result.value("balanced").toBool());
        QCOMPARE(result.value("total").toString(),"-20.00");
        QCOMPARE(result.value("amounts").toList()[0].toString(),"-13.66");
        QCOMPARE(result.value("amounts").toList()[1].toString(),"-6.34");
        QVERIFY(!m.splitAmounts("10",{"ignored","10/3"},true,definition,0).value("valid").toBool());
    }
    void remainderSelection() {
        ImportModel m(storage::document_gateway());const auto definition=QString::fromStdString(Currency("CAD").definition_id());
        auto part=[](const QString& amount,bool transfer=false){return QVariantMap{{"amount",amount},{"transferAmount",transfer}};};
        QCOMPARE(m.chooseSplitRemainder("-10",{part("-1"),part("-9")},definition),1);
        QCOMPARE(m.chooseSplitRemainder("-10",{part("50"),part("-30"),part("-30")},definition),1);
        QCOMPARE(m.chooseSplitRemainder("0",{part("10"),part("-10")},definition),0);
        QCOMPARE(m.chooseSplitRemainder("-10",{part("-1"),part("-9",true)},definition),0);
        QCOMPARE(m.chooseSplitRemainder("-10",{part("-10",true)},definition),-1);
        QCOMPARE(m.chooseSplitRemainder("-92233720368547758.08",{part("-92233720368547758.08"),part("0")},definition),0);
        QCOMPARE(m.chooseSplitRemainder("-10",{part("invalid")},definition),-1);
        auto result=m.splitAmounts("-10",{"-0.25","ignored","-2"},true,definition,1);
        QVERIFY(result.value("balanced").toBool());QCOMPARE(result.value("amounts").toList()[1].toString(),"-7.75");
        QVERIFY(!m.splitAmounts("-10",{"-10"},true,definition,1).value("valid").toBool());
    }
    void splitAmountEditing() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        const auto path=dir.path()+"/doc";create(m,path);
        run(m,"import",{{"path",fixture(dir.path(),"D1/1/2026\nT1000\nPSplits\n^\n")},{"profile","DMY"}});
        const auto batch=selected(m).value("batch");
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto item=[&](const QString& name){return visualItem(window->contentItem(),name);};
        auto press=[&](const QString& name){auto* control=item(name);QVERIFY(control);QVERIFY(QMetaObject::invokeMethod(control,"clicked"));};
        auto type=[&](int index,const QString& value){auto* field=item("editSplitAmount_"+QString::number(index));QVERIFY(field);field->setProperty("text",value);QVERIFY(QMetaObject::invokeMethod(field,"textEdited"));};
        auto enter=[&]{QVERIFY(QMetaObject::invokeMethod(root,"saveEditor"));QTRY_VERIFY(!m.busy());QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));};
        auto saved=[&](int index){return selected(m).value("draft").toMap().value("splits").toList()[index].toMap().value("amount").toString();};
        press("addSplit");QTRY_VERIFY(item("editSplitAmount_1"));type(1,"(1200/3)-100");enter();QCOMPARE(saved(0),"700.00");QCOMPARE(saved(1),"300.00");
        press("addSplit");QTRY_VERIFY(item("editSplitAmount_2"));type(2,"300*3");enter();QCOMPARE(saved(0),"-200.00");
        // A manual first amount prevents saving a mismatch; Keep editing retains it.
        type(0,"0.20");enter();QVERIFY(root->property("dirty").toBool());QCOMPARE(saved(0),"-200.00");
        QVERIFY(!window->close());auto* dialog=root->findChild<QObject*>("splitMismatchDialog");QVERIFY(dialog);QTRY_VERIFY(dialog->property("visible").toBool());
        press("splitKeepEditing");QVERIFY(window->isVisible());QCOMPARE(item("editSplitAmount_0")->property("text").toString(),"0.20");QVERIFY(root->property("dirty").toBool());
        // Reconcile manually and persist without changing the total.
        type(1,"99.80");enter();QCOMPARE(saved(0),"0.20");QVERIFY(selected(m).value("draft").toMap().value("manualSplitAmounts").toBool());
        run(m,"close");run(m,"open",{{"path",path}});run(m,"inspect",{{"batch",batch},{"ordinal",0}});
        QVERIFY(root->property("manualSplitAmounts").toBool());run(m,"commit");
        press("addSplit");QTRY_VERIFY(item("editSplitAmount_3"));type(3,"12");enter();QCOMPARE(saved(0),"0.20");QCOMPARE(selected(m).value("draft").toMap().value("splits").toList().size(),3);
        // Closing the editor asks to change the total, then saves and closes it.
        QVERIFY(QMetaObject::invokeMethod(root,"toggleRecord",Q_ARG(QVariant,batch),Q_ARG(QVariant,0)));
        QTRY_VERIFY(dialog->property("visible").toBool());press("splitChangeAmount");QTRY_VERIFY(!m.busy());QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(selected(m).value("draft").toMap().value("total").toString(),"1,012.00");QCOMPARE(saved(0),"0.20");QVERIFY(root->property("editorClosed").toBool());
        run(m,"undo_edit");QCOMPARE(selected(m).value("draft").toMap().value("total").toString(),"1,000.00");QCOMPARE(saved(0),"0.20");QVERIFY(root->property("manualSplitAmounts").toBool());
        // Exact arithmetic, including a transient sum larger than int64.
        const auto definition=selected(m).value("draft").toMap().value("currencyDefinition").toString();
        auto result=m.splitAmounts("1000",{"0","1100"},true,definition);QVERIFY(result.value("valid").toBool());QCOMPARE(result.value("amounts").toList()[0].toString(),"-100.00");
        result=m.splitAmounts("92233720368547758.07",{"0","92233720368547758.07","0.01"},true,definition);QVERIFY(result.value("valid").toBool());QCOMPARE(result.value("amounts").toList()[0].toString(),"-0.01");
        QVERIFY(!m.splitAmounts("0",{"0","92233720368547758.07","0.02"},true,definition).value("valid").toBool());
        QVERIFY(!m.splitAmounts("1000",{"0","1.001"},true,definition).value("valid").toBool());
    }
    void immediateEditor() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        const auto path=dir.path()+"/doc";create(m,path);run(m,"opening",{{"date","2025-12-31"},{"amount","0.00"}});
        QByteArray bytes;for(int i=0;i<100;++i)bytes+="D1/1/2026\nT-10\nPRow "+QByteArray::number(i)+"\n^\n";
        run(m,"import",{{"path",fixture(dir.path(),bytes)},{"profile","DMY"}});const auto batch=selected(m).value("batch").toString();
        auto* ledger=root->findChild<QQuickItem*>("durableLedger");auto* editor=root->findChild<QQuickItem*>("transactionEditor");auto* payee=root->findChild<QQuickItem*>("durablePayee");QVERIFY(ledger && editor && payee);
        QVERIFY(QTest::qWaitForWindowExposed(window));run(m,"inspect",{{"batch",batch},{"ordinal",40}});QTest::qWait(100);
        QTRY_VERIFY(editor->property("inlineRow").toBool());const auto originalParent=editor->parentItem();
        run(m,"select",{{"row",m.occurrenceIndex(batch,41)}});
        QCOMPARE(editor->parentItem(),originalParent);QVERIFY(editor->property("inlineRow").toBool());
        QCOMPARE(selected(m).value("ordinal").toInt(),40);
        // Toggle the same row closed and open using actual double-clicks.
        auto* row=originalParent->parentItem();const auto point=row->mapToScene(QPointF(100,17)).toPoint();
        QTest::mouseDClick(window,Qt::LeftButton,Qt::NoModifier,point);QTRY_VERIFY(!m.busy());QTRY_VERIFY(!editor->isVisible());QCOMPARE(row->height(),34.0);
        QTest::mouseDClick(window,Qt::LeftButton,Qt::NoModifier,point);QTRY_VERIFY(!m.busy());QTRY_VERIFY(editor->isVisible());QTRY_VERIFY(editor->property("inlineRow").toBool());
        payee->setProperty("text","Row 40 Stefan");QVERIFY(QMetaObject::invokeMethod(payee,"textEdited"));payee->forceActiveFocus();payee->setProperty("cursorPosition",13);
        const auto y=editor->mapToScene(QPointF(0,0)).y();QTest::keyClick(window,Qt::Key_Return);QTRY_VERIFY(!m.busy());
        QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));QTRY_COMPARE(selected(m).value("draft").toMap().value("payee").toString(),QString("Row 40 Stefan"));
        QVERIFY(m.state().value("canUndoEdit").toBool());
        QTRY_VERIFY(payee->hasActiveFocus());QTRY_VERIFY(qAbs(editor->mapToScene(QPointF(0,0)).y()-y)<2);QCOMPARE(payee->property("cursorPosition").toInt(),13);
        QCOMPARE(m.state().value("selectionIndex").toInt(),m.occurrenceIndex(batch,40));QVERIFY(m.state().value("canUndoEdit").toBool());
        if(qEnvironmentVariableIsSet("ISPENTIT_EDITOR_SCREENSHOT"))QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_EDITOR_SCREENSHOT")));
        payee->setProperty("text","Second edit");QVERIFY(QMetaObject::invokeMethod(payee,"textEdited"));QTest::keyClick(window,Qt::Key_Return);QTRY_VERIFY(!m.busy());QVERIFY(m.error().isEmpty());
        QVERIFY(QMetaObject::invokeMethod(root,"undoEdit"));QVERIFY(!root->findChild<QObject*>("actionUndoConfirm")->property("visible").toBool());QTRY_VERIFY(!m.busy());QTRY_COMPARE(payee->property("text").toString(),QString("Row 40 Stefan"));
        QVERIFY(QMetaObject::invokeMethod(root,"undoEdit"));QVERIFY(!root->findChild<QObject*>("actionUndoConfirm")->property("visible").toBool());QTRY_VERIFY(!m.busy());QTRY_COMPARE(payee->property("text").toString(),QString("Row 40"));QVERIFY(m.state().value("canUndoEdit").toBool()); // The import remains the common head.
        auto* total=root->findChild<QQuickItem*>("durableTotal");QVERIFY(total);total->setProperty("text","-11.001");QVERIFY(QMetaObject::invokeMethod(total,"textEdited"));total->forceActiveFocus();QTest::keyClick(window,Qt::Key_Return);QTRY_VERIFY(!m.busy());QVERIFY(!root->property("splitEditMessage").toString().isEmpty());QVERIFY(root->property("dirty").toBool());QCOMPARE(selected(m).value("draft").toMap().value("total").toString(),QString("-10.00"));
        QTRY_VERIFY(total->hasActiveFocus());QTest::keyClick(window,Qt::Key_Escape);QTRY_VERIFY(!root->property("dirty").toBool());QCOMPARE(total->property("text").toString(),QString("-10.00"));
        payee->setProperty("text","Persistent edit");QVERIFY(QMetaObject::invokeMethod(payee,"textEdited"));payee->forceActiveFocus();QTest::keyClick(window,Qt::Key_Return);QTRY_VERIFY(!m.busy());QVERIFY(m.error().isEmpty());
        run(m,"close");run(m,"open",{{"path",path}});run(m,"inspect",{{"batch",batch},{"ordinal",40}});
        QCOMPARE(payee->property("text").toString(),QString("Persistent edit"));QVERIFY(!m.state().value("canUndoEdit").toBool());
        run(m,"commit");payee->setProperty("text","Committed edit");QVERIFY(QMetaObject::invokeMethod(payee,"textEdited"));payee->forceActiveFocus();QTest::keyClick(window,Qt::Key_Return);QTRY_VERIFY(!m.busy());QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));QCOMPARE(selected(m).value("draft").toMap().value("payee").toString(),QString("Committed edit"));
        run(m,"undo_edit");QCOMPARE(payee->property("text").toString(),QString("Persistent edit"));
        auto* date=root->findChild<QQuickItem*>("durableDate");QVERIFY(date);date->setProperty("text","2026-02-01");QVERIFY(QMetaObject::invokeMethod(date,"textEdited"));date->forceActiveFocus();QTest::keyClick(window,Qt::Key_Return);QTRY_VERIFY(!m.busy());QVERIFY(m.error().isEmpty());QTRY_VERIFY(date->hasActiveFocus());QTRY_VERIFY(date->mapToItem(ledger,QPointF(0,0)).y()>=0 && date->mapToItem(ledger,QPointF(0,date->height())).y()<=ledger->height());QCOMPARE(selected(m).value("ordinal").toInt(),40);
    }
    void ledgerInteractions() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
        auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        const auto path=dir.path()+"/doc";create(m,path);
        run(m,"opening",{{"date","2026-01-01"},{"amount","100.00"}});
        const auto source=fixture(dir.path(),"D1/5/2026\nT-10.00\nPSynthetic\n^\n");
        run(m,"import",{{"path",source},{"profile","DMY"}});
        // This interaction fixture uses chronological row positions.
        run(m,"query",{{"sort",0},{"descending",false}});
        const auto batch=selected(m).value("batch").toString();
        QCOMPARE(m.state().value("committed").toString(),QString("100.00"));
        QCOMPARE(m.state().value("projected").toString(),QString("90.00"));
        QVariantMap checking;
        for(const auto& value:m.state().value("accounts").toList()) if(value.toMap().value("id").toString()=="1") checking=value.toMap();
        QVERIFY(!checking.isEmpty());
        QCOMPARE(checking.value("balance").toString(),QString("90.00"));
        QCOMPARE(m.state().value("balance").toString(),QString("90.00"));
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto shown=[&](const char* name){return visualItem(window->contentItem(),QString::fromLatin1(name));};
        QQuickItem* balance=nullptr;
        QTRY_VERIFY(balance=shown("accountBalance_1"));
        QTRY_COMPARE(balance->property("text").toString(),QString("Balance CAD 90.00"));
        QVERIFY(!root->findChild<QQuickItem*>("projectedLedger"));
        run(m,"create_account",{{"id","2"},{"name","Japan"},{"currency","JPY"},{"date","2026-01-01"}});
        QCOMPARE(m.state().value("accountId").toString(),QString("2"));
        checking=QVariantMap{};
        for(const auto& value:m.state().value("accounts").toList()) if(value.toMap().value("id").toString()=="1") checking=value.toMap();
        QCOMPARE(checking.value("balance").toString(),QString("90.00"));
        QTRY_VERIFY(balance=shown("accountBalance_1"));
        QTRY_COMPARE(balance->property("text").toString(),QString("Balance CAD 90.00"));
        run(m,"select_account",{{"id","1"}});
        QTRY_VERIFY(balance=shown("accountBalance_1"));
        QTRY_COMPARE(balance->property("text").toString(),QString("Balance CAD 90.00"));
        const int draftRow=m.occurrenceIndex(batch,0);QVERIFY(draftRow>=0);
        run(m,"select",{{"row",draftRow}});
        auto* payee=root->findChild<QQuickItem*>("durablePayee");QVERIFY(payee);
        payee->setProperty("text","Unsaved bulk");QVERIFY(QMetaObject::invokeMethod(payee,"textEdited"));
        QVERIFY(root->property("dirty").toBool());
        auto* bulkDialog=root->findChild<QObject*>("bulkDialog");auto* reapplyDialog=root->findChild<QObject*>("reapplyDialog");
        QVERIFY(bulkDialog && reapplyDialog);
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("deleteSelectedContext"),"triggered"));
        auto* unsaved=root->findChild<QObject*>("unsavedDialog");QVERIFY(unsaved);QTRY_VERIFY(unsaved->property("visible").toBool());
        QVERIFY(!bulkDialog->property("visible").toBool());QVERIFY(!reapplyDialog->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("guardStay"),"clicked"));
        QTRY_VERIFY(!unsaved->property("visible").toBool());
        QCOMPARE(root->property("currentPage").toString(),QString("ledger"));QVERIFY(root->property("dirty").toBool());
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("rulesNavigation"),"clicked"));
        QTRY_VERIFY(unsaved->property("visible").toBool());
        QVERIFY(!bulkDialog->property("visible").toBool());QVERIFY(!reapplyDialog->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("guardStay"),"clicked"));
        QTRY_VERIFY(!unsaved->property("visible").toBool());
        QCOMPARE(root->property("currentPage").toString(),QString("ledger"));
        QVERIFY(QMetaObject::invokeMethod(root,"loadEditor"));QVERIFY(!root->property("dirty").toBool());
        auto* dateCol=shown("ledgerColumn_0");
        auto* payeeCol=shown("ledgerColumn_1");
        auto* categoryCol=shown("ledgerColumn_2");
        auto* withdrawalCol=shown("ledgerColumn_3");
        auto* depositCol=shown("ledgerColumn_4");
        auto* balanceCol=shown("ledgerColumn_5");
        QVERIFY(dateCol && payeeCol && categoryCol && withdrawalCol && depositCol && balanceCol);
        QTRY_VERIFY(payeeCol->width()>dateCol->width());
        QTRY_VERIFY(payeeCol->width()>categoryCol->width());
        QTRY_VERIFY(payeeCol->width()>withdrawalCol->width());
        QTRY_VERIFY(payeeCol->width()>depositCol->width());
        QTRY_VERIFY(payeeCol->width()>balanceCol->width());
        run(m,"commit");
        QByteArray rows;
        for(int i=0;i<40;++i) rows+="D2/1/2026\nT-1.00\nPRow "+QByteArray::number(i)+"\n^\n";
        run(m,"import",{{"path",fixture(dir.path(),rows)},{"profile","DMY"}});run(m,"commit");
        const int last=m.rowCount()-1;QVERIFY(last>40);
        run(m,"select",{{"row",last}});run(m,"select",{{"row",last-1},{"range",true}});
        QCOMPARE(m.state().value("selectionCount").toInt(),2);
        auto* ledger=root->findChild<QQuickItem*>("durableLedger");QVERIFY(ledger);
        auto* bar=root->findChild<QQuickItem*>("ledgerScrollBar");QVERIFY(bar);QTRY_VERIFY(bar->isVisible());QVERIFY(bar->width()>=16);QVERIFY(bar->property("interactive").toBool());
        const auto oldPosition=bar->property("position").toDouble();
        const auto thumb=bar->property("visualPosition").toDouble()+bar->property("visualSize").toDouble()/2;
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,bar->mapToScene(QPointF(bar->width()/2,bar->height()*thumb)).toPoint());
        const double destination=oldPosition>0.3?0.15:0.85;
        QTest::mouseMove(window,bar->mapToScene(QPointF(bar->width()/2,bar->height()*destination)).toPoint(),30);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,bar->mapToScene(QPointF(bar->width()/2,bar->height()*destination)).toPoint());
        QTRY_VERIFY(bar->property("position").toDouble()!=oldPosition);

        auto visibleRow=[&]{
            int index=-1;const double y=ledger->property("contentY").toDouble();
            if(!QMetaObject::invokeMethod(ledger,"indexAt",Q_RETURN_ARG(int,index),Q_ARG(double,1.0),Q_ARG(double,y+1))) return -1;
            return index;
        };
        QTest::qWait(100);ledger->setProperty("contentY",ledger->property("originY").toDouble()+450);QTest::qWait(50);
        QVERIFY(ledger->property("contentY").toDouble()>300);
        const int anchorRow=visibleRow();QVERIFY2(anchorRow>2,qPrintable(QString("anchor %1 y %2 origin %3 count %4").arg(anchorRow).arg(ledger->property("contentY").toDouble()).arg(ledger->property("originY").toDouble()).arg(ledger->property("count").toInt())));
        const auto anchorId=m.rowIdentity(anchorRow);QVERIFY(!anchorId.isEmpty());
        const auto sameAnchor=[&]{return visibleRow()==m.occurrenceIndex(anchorId.value("batch").toString(),anchorId.value("ordinal").toInt());};
        QVERIFY(QMetaObject::invokeMethod(root,"chooseLedgerCategory",Q_ARG(QVariant,(QVariantMap{{"id",""},{"path","Uncategorized"}}))));
        QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QTRY_VERIFY(!bulkDialog->property("visible").toBool());
        QTRY_VERIFY2(sameAnchor(),qPrintable(QString("apply row %1 y %2").arg(visibleRow()).arg(ledger->property("contentY").toDouble())));
        QVERIFY(ledger->property("contentY").toDouble()>0);
        window->resize(720,560);QTest::qWait(100);
        QCOMPARE(window->width(),720);QCOMPARE(window->height(),560);
        for(const char* name:{"sidebarToggle","navigationBack","navigationForward"}) {
            auto* item=root->findChild<QQuickItem*>(name);QVERIFY(item);QVERIFY(item->isVisible());
            const auto point=item->mapToScene(QPointF(item->width()/2,item->height()/2));
            QVERIFY2(point.x()>=0 && point.x()<window->width() && point.y()>=0 && point.y()<window->height(),name);
        }
        auto* scroll=root->findChild<QQuickItem*>("ledgerScroll");QVERIFY(scroll);
        QTRY_VERIFY(scroll->property("contentWidth").toDouble()>=1080);
    }
    void passwordChange() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        const auto path=dir.path()+"/protected.ispentit";
        run(m,"create",{{"path",path},{"protected",true},{"password","synthetic-password"},{"confirmation","synthetic-password"},{"name","Synthetic"},{"currency","CAD"}});
        QVERIFY(m.state().value("passwordProtected").toBool());QVERIFY(m.passwordMatches("synthetic-password"));QVERIFY(!m.passwordMatches("wrong"));
        run(m,"opening",{{"date","2026-01-01"},{"amount","12.34"}});
        run(m,"import",{{"path",fixture(dir.path(),"D2026-02-01\nT-10.00\nPOriginal payee\n^\n")}});
        auto draft=selected(m).value("draft").toMap();draft["payee"]="Renamed payee";draft["payeeTouched"]=true;run(m,"save",draft);
        QVERIFY(m.state().value("canUndoAction").toBool());const auto undo=m.state().value("actionUndo").toMap();
        run(m,"change_password",{{"current","synthetic-password"},{"password","one"},{"confirmation","two"}},false);
        QVERIFY(m.error().contains("do not match"));QVERIFY(m.passwordMatches("synthetic-password"));
        run(m,"change_password",{{"current","synthetic-password"},{"password",""},{"confirmation",""}},false);
        QVERIFY(m.error().contains("Enter a password"));QVERIFY(m.passwordMatches("synthetic-password"));
        run(m,"change_password",{{"current","wrong"},{"password","next-password"},{"confirmation","next-password"}},false);
        QVERIFY(m.error().contains("does not match"));
        run(m,"change_password",{{"current","synthetic-password"},{"password","synthetic-password"},{"confirmation","synthetic-password"}});
        QVERIFY(m.state().value("passwordNotice").toString().contains("already"));
        window->setProperty("currentPage","settings");
        auto* current=root->findChild<QObject*>("currentPassword");auto* next=root->findChild<QObject*>("newPassword");
        auto* confirm=root->findChild<QObject*>("confirmPassword");auto* button=root->findChild<QObject*>("changePassword");
        auto* reminder=root->findChild<QObject*>("passwordBackupReminder");auto* missing=root->findChild<QObject*>("passwordMissingNote");
        QVERIFY(current && next && confirm && button && reminder && missing);
        QCOMPARE(reminder->property("text").toString(),QString("Making a backup before changing the password is a good idea."));
        QVERIFY(current->property("enabled").toBool());QVERIFY(!missing->property("visible").toBool());QVERIFY(!button->property("enabled").toBool());
        next->setProperty("text","next-password");confirm->setProperty("text","other-password");QVERIFY(!button->property("enabled").toBool());
        confirm->setProperty("text","next-password");QVERIFY(!button->property("enabled").toBool());
        current->setProperty("text","wrong");QVERIFY(!button->property("enabled").toBool());
        current->setProperty("text","synthetic-password");QTRY_VERIFY(button->property("enabled").toBool());
        QVERIFY(QMetaObject::invokeMethod(button,"clicked"));QTRY_VERIFY(!m.busy());QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QCOMPARE(current->property("text").toString(),QString());QCOMPARE(next->property("text").toString(),QString());QCOMPARE(confirm->property("text").toString(),QString());
        QVERIFY(m.state().value("passwordNotice").toString().contains("Password changed"));QVERIFY(m.state().value("canUndoAction").toBool());
        run(m,"undo_action",undo);QCOMPARE(selected(m).value("draft").toMap().value("payee").toString(),QString("Original payee"));
        run(m,"close");run(m,"unlock",{{"path",path},{"password","synthetic-password"}},false);run(m,"unlock",{{"path",path},{"password","next-password"}});
        bool found=false;for(int i=0;i<m.rowCount();++i) if(m.rowRecord(i).value("payee").toString()=="Original payee") found=true;QVERIFY(found);
        window->setProperty("currentPage","settings");
        current->setProperty("text","next-password");next->setProperty("text","");confirm->setProperty("text","");
        QTRY_VERIFY(button->property("enabled").toBool());
        QVERIFY(QMetaObject::invokeMethod(button,"clicked"));
        auto* dialog=root->findChild<QObject*>("removePasswordDialog");QVERIFY(dialog);QTRY_VERIFY(dialog->property("visible").toBool());
        checkDialogButtons(dialog,{"confirmRemovePassword","cancelRemovePassword"});
        QVERIFY(QMetaObject::invokeMethod(root->findChild<QObject*>("cancelRemovePassword"),"clicked"));
        QTRY_VERIFY(!dialog->property("visible").toBool());QVERIFY(m.state().value("passwordProtected").toBool());
        QVERIFY(QMetaObject::invokeMethod(button,"clicked"));QTRY_VERIFY(dialog->property("visible").toBool());
        auto* remove=visualItem(window->contentItem(),"confirmRemovePassword");QVERIFY(remove);
        remove->forceActiveFocus();QTest::keyClick(window,Qt::Key_Space);
        QTRY_VERIFY(!m.busy());QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QVERIFY(!m.state().value("passwordProtected").toBool());QVERIFY(!current->property("enabled").toBool());QVERIFY(missing->property("visible").toBool());
        QVERIFY(!button->property("enabled").toBool());
        next->setProperty("text","third-password");confirm->setProperty("text","third-password");QTRY_VERIFY(button->property("enabled").toBool());
        QVERIFY(QMetaObject::invokeMethod(button,"clicked"));QTRY_VERIFY(!m.busy());QVERIFY2(m.error().isEmpty(),qPrintable(m.error()));
        QVERIFY(m.state().value("passwordProtected").toBool());
        run(m,"close");run(m,"open",{{"path",path}},false);run(m,"unlock",{{"path",path},{"password","third-password"}});
        found=false;for(int i=0;i<m.rowCount();++i) if(m.rowRecord(i).value("payee").toString()=="Original payee") found=true;QVERIFY(found);
    }
    void ledgerColumnLayout() {
        QTemporaryDir dir;ImportModel m(storage::document_gateway());
        const QString payeeText="Northside Hardware and Garden Supply invoice 2026-0144 for the workshop shelves";
        const QString memoText="This memo is deliberately long so the split line truncates in the ledger preview and the tooltip can show every word of it without losing the ending of the sentence.";
        QSettings().setValue("Ledger/accountColumns",QStringList{"10","10","10","10","10","10"});
        QVERIFY(m.ledgerColumnWidths(false).isEmpty());
        QVariantList reportWidths;for(int i=0;i<7;++i) reportWidths<<240;
        QVERIFY(m.saveLedgerColumnWidths(true,reportWidths));
        QStringList remembered;
        {
        QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&m);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        create(m,dir.path()+"/doc");
        run(m,"opening",{{"date","2026-01-01"},{"amount","0.00"}});
        const auto source=fixture(dir.path(),("D1/5/2026\nT-10.00\nP"+payeeText+"\n^\nD2/5/2026\nT-12.00\nPSplit purchase\nSFood\nE"+memoText+"\n$-2.00\nSTravel\nEFare\n$-10.00\n^\n").toUtf8());
        run(m,"import",{{"path",source},{"profile","DMY"}});
        QVERIFY(QTest::qWaitForWindowExposed(window));
        auto shown=[&](const char* name){return visualItem(window->contentItem(),QString::fromLatin1(name));};
        QQuickItem* payeeCol=nullptr;QQuickItem* categoryCol=nullptr;
        QTRY_VERIFY(payeeCol=shown("ledgerColumn_1"));QTRY_VERIFY(categoryCol=shown("ledgerColumn_2"));
        QTRY_VERIFY(payeeCol->width()>categoryCol->width());
        auto* dimple=shown("ledgerColumnDimple_1");QVERIFY(dimple);QVERIFY(dimple->isVisible());QCOMPARE(dimple->width(),3.0);
        auto* edge=shown("ledgerColumnEdge_1");QVERIFY(edge);QCOMPARE(edge->width(),dimple->width());QCOMPARE(edge->x(),dimple->x());
        const auto loadedReport=root->property("reportLedgerWidths").toList();
        QCOMPARE(loadedReport.size(),7);
        for(const auto& value:loadedReport) QCOMPARE(value.toInt(),240);
        const auto payeeBeforeClick=payeeCol->width();
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,payeeCol->mapToScene(QPointF(payeeCol->width()/2,payeeCol->height()/2)).toPoint());
        QTRY_COMPARE(m.state().value("sort").toInt(),1);
        QVERIFY(qAbs(payeeCol->width()-payeeBeforeClick)<0.5);
        auto* handle=shown("ledgerColumnResize_2");QVERIFY(handle);
        const auto payeeBefore=payeeCol->width();const auto categoryBefore=categoryCol->width();
        const auto start=handle->mapToScene(QPointF(handle->width()/2,handle->height()/2)).toPoint();
        const auto widened=start+QPoint(180,0);
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,start);
        QTest::mouseMove(window,widened,30);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,widened);
        QTRY_VERIFY(categoryCol->width()>=categoryBefore+160);
        QVERIFY(qAbs(payeeCol->width()-payeeBefore)<=1.0);
        const auto lockedCategory=categoryCol->width();
        const auto saved=QSettings().value("Ledger/accountColumns").toStringList();
        QCOMPARE(saved.size(),6);
        QCOMPARE(saved.at(2).toInt(),qRound(lockedCategory));
        window->resize(1700,900);QTest::qWait(100);
        QVERIFY(qAbs(categoryCol->width()-lockedCategory)<0.5);
        std::function<QQuickItem*(QQuickItem*,const QString&,const QString&)> findText=[&](QQuickItem* item,const QString& prefix,const QString& text)->QQuickItem*{
            if(!item) return nullptr;
            if(item->objectName().startsWith(prefix) && item->property("text").toString()==text) return item;
            for(auto* child:item->childItems()) if(auto* found=findText(child,prefix,text)) return found;
            return nullptr;
        };
        auto* payeeHandle=shown("ledgerColumnResize_1");QVERIFY(payeeHandle);
        const auto payeeStart=payeeHandle->mapToScene(QPointF(payeeHandle->width()/2,payeeHandle->height()/2)).toPoint();
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,payeeStart);
        QTest::mouseMove(window,payeeStart-QPoint(800,0),30);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,payeeStart-QPoint(800,0));
        QVariant payeeMinimum;QVERIFY(QMetaObject::invokeMethod(root,"ledgerColumnMinimum",Q_RETURN_ARG(QVariant,payeeMinimum),Q_ARG(QVariant,QVariant(1)),Q_ARG(QVariant,QVariant(false))));
        QTRY_VERIFY(qAbs(payeeCol->width()-payeeMinimum.toDouble())<=1.0);
        QVERIFY(qAbs(categoryCol->width()-lockedCategory)<0.5);
        QQuickItem* payeeLabel=nullptr;QTRY_VERIFY(payeeLabel=findText(window->contentItem(),"ledgerCellText_",payeeText));
        QVERIFY(payeeLabel->property("truncated").toBool());
        const auto tipName=payeeLabel->objectName().replace("ledgerCellText_","ledgerCellTip_");
        auto* tip=window->findChild<QObject*>(tipName);
        if(!tip && payeeLabel->parentItem()) for(auto* child:payeeLabel->parentItem()->children()) if(child->objectName()==tipName) tip=child;
        if(!tip) {
            QString dump;
            if(auto* cell=payeeLabel->parentItem()) for(auto* child:cell->children()) dump+=QString(child->metaObject()->className())+" "+child->objectName()+"\n";
            QVERIFY2(tip,qPrintable(dump));
        }
        for(int attempt=0;attempt<6 && !tip->property("visible").toBool();++attempt) {
            QTest::mouseMove(window,QPoint(2,2));QTest::qWait(20);
            QTest::mouseMove(window,payeeLabel->mapToScene(QPointF(8,payeeLabel->height()/2)).toPoint());
            QTest::qWait(400);
        }
        QVERIFY(tip->property("visible").toBool());
        QCOMPARE(tip->property("text").toString().replace("\n",""),payeeText);
        const auto rowName=payeeLabel->objectName().mid(QString("ledgerCellText_").size());
        const auto row=rowName.left(rowName.lastIndexOf('_'));
        std::function<QQuickItem*(QQuickItem*,const QString&)> findVisual=[&](QQuickItem* item,const QString& name)->QQuickItem*{
            if(!item) return nullptr;
            if(item->objectName()==name) return item;
            for(auto* child:item->childItems()) if(auto* found=findVisual(child,name)) return found;
            return nullptr;
        };
        auto* dateLabel=findVisual(window->contentItem(),"ledgerCellText_"+row+"_0");QVERIFY(dateLabel);
        QVERIFY(!dateLabel->property("truncated").toBool());
        QTest::mouseMove(window,dateLabel->mapToScene(QPointF(8,dateLabel->height()/2)).toPoint());
        QTest::qWait(500);
        QVERIFY(!tip->property("visible").toBool());
        const auto dateTipName="ledgerCellTip_"+row+"_0";
        auto* dateTip=window->findChild<QObject*>(dateTipName);
        if(!dateTip && dateLabel->parentItem()) for(auto* child:dateLabel->parentItem()->children()) if(child->objectName()==dateTipName) dateTip=child;
        QVERIFY(dateTip);QVERIFY(!dateTip->property("visible").toBool());
        QQuickItem* toggle=nullptr;
        std::function<void(QQuickItem*)> seekToggle=[&](QQuickItem* item){
            if(!item || toggle) return;
            if(item->objectName().startsWith("splitToggle_") && item->isVisible()) toggle=item;
            for(auto* child:item->childItems()) seekToggle(child);
        };
        seekToggle(window->contentItem());
        QVERIFY(toggle);
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,toggle->mapToScene(QPointF(toggle->width()/2,toggle->height()/2)).toPoint());
        QQuickItem* memo=nullptr;QTRY_VERIFY(memo=findText(window->contentItem(),"ledgerSplitMemo_",memoText));
        QVERIFY(memo->property("truncated").toBool());
        auto* memoHost=memo->parentItem();QVERIFY(memoHost);
        const auto memoPoint=memoHost->mapToScene(QPointF(memoHost->width()/2,memoHost->height()/2)).toPoint();
        QVERIFY2(QRectF(memoHost->mapToScene(QPointF(0,0)),QSizeF(memoHost->width(),memoHost->height())).contains(memoPoint),qPrintable(QString("memo %1,%2 %3x%4").arg(memoPoint.x()).arg(memoPoint.y()).arg(memoHost->width()).arg(memoHost->height())));
        const auto memoTipName=memo->objectName().replace("ledgerSplitMemo_","ledgerSplitMemoTip_");
        auto* memoTip=window->findChild<QObject*>(memoTipName);
        if(!memoTip) for(auto* child:memo->children()) if(child->objectName()==memoTipName) memoTip=child;
        if(!memoTip && memo->parentItem()) for(auto* child:memo->parentItem()->children()) if(child->objectName()==memoTipName) memoTip=child;
        QVERIFY(memoTip);
        for(int attempt=0;attempt<6 && !memoTip->property("visible").toBool();++attempt) {
            QTest::mouseMove(window,QPoint(2,2));QTest::qWait(20);
            QTest::mouseMove(window,memoHost->mapToScene(QPointF(memoHost->width()/2,memoHost->height()/2)).toPoint());
            QTest::qWait(400);
        }
        QVERIFY(memoTip->property("visible").toBool());
        QCOMPARE(memoTip->property("text").toString().replace("\n",""),memoText);
        const auto categoryBeforeFit=categoryCol->width();
        payeeHandle=shown("ledgerColumnResize_1");QVERIFY(payeeHandle);
        QTest::mouseDClick(window,Qt::LeftButton,Qt::NoModifier,payeeHandle->mapToScene(QPointF(payeeHandle->width()/2,payeeHandle->height()/2)).toPoint());
        QTRY_VERIFY(!payeeLabel->property("truncated").toBool());
        QVERIFY(payeeCol->width()>payeeMinimum.toDouble()+20);
        QVERIFY(qAbs(categoryCol->width()-categoryBeforeFit)<0.5);
        auto* dateCol=shown("ledgerColumn_0");QVERIFY(dateCol);
        const auto dateBeforeFit=dateCol->width();
        const auto payeeFitted=payeeCol->width();
        auto* dateHandle=shown("ledgerColumnResize_0");QVERIFY(dateHandle);
        QTest::mouseDClick(window,Qt::LeftButton,Qt::NoModifier,dateHandle->mapToScene(QPointF(dateHandle->width()/2,dateHandle->height()/2)).toPoint());
        QVariant dateMinimum;QVERIFY(QMetaObject::invokeMethod(root,"ledgerColumnMinimum",Q_RETURN_ARG(QVariant,dateMinimum),Q_ARG(QVariant,QVariant(0)),Q_ARG(QVariant,QVariant(false))));
        QTRY_VERIFY(dateCol->width()+0.5>=dateMinimum.toDouble());
        QVERIFY(dateCol->width()<=dateBeforeFit+0.5);
        if(dateBeforeFit>dateMinimum.toDouble()+8) QVERIFY(dateCol->width()<dateBeforeFit-4);
        QVERIFY(qAbs(payeeCol->width()-payeeFitted)<0.5);
        QVERIFY(!dateLabel->property("truncated").toBool());
        const auto finalCategory=categoryCol->width();const auto finalPayee=payeeCol->width();
        window->resize(720,560);QTest::qWait(100);
        auto* apply=root->findChild<QQuickItem*>("applyFilter");QVERIFY(apply);
        const auto applyPoint=apply->mapToScene(QPointF(apply->width()/2,apply->height()/2));
        QVERIFY(applyPoint.x()>=0 && applyPoint.x()<window->width() && applyPoint.y()>=0 && applyPoint.y()<window->height());
        auto* scroll=root->findChild<QQuickItem*>("ledgerScroll");QVERIFY(scroll);
        QTRY_VERIFY(scroll->property("contentWidth").toDouble()>scroll->property("availableWidth").toDouble()+1);
        QVERIFY(qAbs(categoryCol->width()-finalCategory)<0.5);
        QVERIFY(qAbs(payeeCol->width()-finalPayee)<0.5);
        remembered=QSettings().value("Ledger/accountColumns").toStringList();
        }
        QQmlApplicationEngine reopened;reopened.rootContext()->setContextProperty("workflow",&m);reopened.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!reopened.rootObjects().isEmpty());auto* again=reopened.rootObjects().first();auto* againWindow=qobject_cast<QQuickWindow*>(again);QVERIFY(againWindow);
        QVERIFY(QTest::qWaitForWindowExposed(againWindow));
        auto* restoredCategory=visualItem(againWindow->contentItem(),"ledgerColumn_2");
        auto* restoredPayee=visualItem(againWindow->contentItem(),"ledgerColumn_1");
        QTRY_VERIFY(restoredCategory && restoredPayee);
        QTRY_COMPARE(qRound(restoredCategory->width()),remembered.at(2).toInt());
        QTRY_COMPARE(qRound(restoredPayee->width()),remembered.at(1).toInt());
        againWindow->close();
        QVERIFY(!m.saveLedgerColumnWidths(false,QVariantList{100,100,100}));
        QVERIFY(m.error().contains("column widths"));
        QCOMPARE(QSettings().value("Ledger/accountColumns").toStringList(),remembered);
    }
};
int main(int argc,char** argv) {
    QGuiApplication app(argc,argv);app.setFont(QFont("Helvetica Neue",13));applyISpentItControlsStyle();
    ImportUiTests tests;return QTest::qExec(&tests,argc,argv);
}
#include "import_model_tests.moc"
