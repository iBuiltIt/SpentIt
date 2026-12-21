#include "import_model.hpp"
#include <ispentit/storage_document_gateway.hpp>
#include <QTest>
#include <QSignalSpy>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QFile>
#include <QSettings>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QQuickItem>
#include "controls_style.hpp"
#include "manual_review_preferences.h"
#include <QFont>
#include <QJSValue>
using namespace ispentit;
class CategoryUiTests : public QObject {
    Q_OBJECT
    QTemporaryDir settings;
    static QQuickItem* visual(QQuickItem* item,const QString& name){if(item->objectName()==name)return item;for(auto* child:item->childItems())if(auto* found=visual(child,name))return found;return nullptr;}
    static QObject* object(QObject* root,const QString& name){if(auto* item=root->findChild<QObject*>(name))return item;auto* window=qobject_cast<QQuickWindow*>(root);return window?visual(window->contentItem(),name):nullptr;}
    static bool click(QObject* root,const QString& name){auto* item=object(root,name);return item && item->property("enabled").toBool() && item->property("visible").toBool() && QMetaObject::invokeMethod(item,"clicked");}
    static bool edit(QObject* root,const QString& name,const QString& value){auto* item=object(root,name);return item && item->setProperty("text",value) && QMetaObject::invokeMethod(item,"textEdited");}
    static bool pointer(QQuickWindow* window,QObject* root,const QString& name){auto* item=qobject_cast<QQuickItem*>(object(root,name));if(!item || !item->isEnabled() || !item->isVisible())return false;const auto p=item->mapToScene(QPointF(item->width()/2,item->height()/2)).toPoint();if(!QRect(0,0,window->width(),window->height()).contains(p))return false;QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,p);return true;}
    void wait(ImportModel& m,bool success=true){QTRY_VERIFY_WITH_TIMEOUT(!m.busy(),30000);QVERIFY2(m.error().isEmpty()==success,qPrintable(m.error()));}
    void run(ImportModel& m,const QString& action,const QVariantMap& args={},bool success=true){auto request=args;if(action=="import" && !request.contains("account"))request["account"]=m.state().value("accountId");m.command(action,request);wait(m,success);if(success && action=="import"){for(const auto& item:m.state().value("importCategoryDecisions").toList()){const auto d=item.toMap();run(m,"resolve_import_categories",{{"source",d.value("source")},{"selected",d.value("names")}});}}if(success && (action=="create" || action=="open" || action=="unlock")) {const auto pinned=pinUnsavedAutomaticReviewOff(m);QVERIFY2(pinned.isEmpty(),qPrintable(pinned));}}
    static QVariantMap selected(const ImportModel& m){return m.state().value("selected").toMap();}
    void applyCategory(ImportModel& m,QObject* root){
        auto* field=qobject_cast<QQuickItem*>(object(root,"categoryName"));QVERIFY(field);
        field->forceActiveFocus();QTest::keyClick(qobject_cast<QQuickWindow*>(root),Qt::Key_Return);wait(m);
        QTRY_VERIFY(!root->property("categoryDirty").toBool());
        QVERIFY(!object(root,"categoryChangePreview"));
    }
    void menu(ImportModel& m,QObject* root,const QString& id,const QString& action){
        auto* list=qobject_cast<QQuickItem*>(object(root,"catalogList"));QVERIFY(list);
        auto cats=m.state().value("categories").toList();int index=-1;
        for(int i=0;i<cats.size();++i)if(cats[i].toMap().value("id").toString()==id){index=i;break;}
        QVERIFY(index>=0);
        // Search makes the target the sole row, independent of catalog ordering and scrolling.
        QVERIFY(edit(root,"catalogSearch",cats[index].toMap().value("path").toString()));QTest::qWait(30);
        auto point=list->mapToScene(QPointF(40,15)).toPoint();
        QTest::mouseClick(qobject_cast<QQuickWindow*>(root),Qt::RightButton,Qt::NoModifier,point);
        QTRY_VERIFY(object(root,"categoryContextMenu")->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(object(root,action),"triggered"));
        QVERIFY(QMetaObject::invokeMethod(object(root,"categoryContextMenu"),"close"));
    }
    QString createCategory(ImportModel& m,QObject* root,const QString& name){
        if(!click(root,"newCategory"))qFatal("Category creation unavailable");
        QTest::qWait(30);
        if(!edit(root,"categoryName",name))qFatal("Inline category field unavailable");
        applyCategory(m,root);return m.state().value("categorySelected").toMap().value("id").toString();
    }
    static QVariantList catalogRows(QObject* root){
        auto value=object(root,"catalogList")->property("model");
        if(value.metaType()==QMetaType::fromType<QJSValue>())value=value.value<QJSValue>().toVariant();
        return value.toList();
    }
    static QStringList catalogNames(QObject* root){QStringList names;for(const auto& row:catalogRows(root))if(!row.toMap().value("account").toBool())names.append(row.toMap().value("path").toString());return names;}
    void checkSelected(QObject* root,const QString& id){
        QTRY_COMPARE(root->property("categorySelection").toString(),id);
        QTest::qWait(30);
        const auto rows=catalogRows(root);auto* list=object(root,"catalogList");const auto index=list->property("currentIndex").toInt();
        QVERIFY(index>=0 && index<rows.size());QCOMPARE(rows[index].toMap().value("id").toString(),id);
        const auto y=index*30.0-list->property("contentY").toDouble();QVERIFY(y>=-1 && y+30<=list->property("height").toDouble()+1);
    }
private slots:
    void initTestCase(){QCoreApplication::setOrganizationName("iSpentItTests");QCoreApplication::setApplicationName("CategoryUi");QSettings::setDefaultFormat(QSettings::IniFormat);QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settings.path());QSettings::setPath(QSettings::IniFormat,QSettings::SystemScope,settings.path());}
    void init(){QSettings().clear();}
    void deleteUnusedAfterIncomeToggle_data() {
        QTest::addColumn<bool>("unresolvedTransfer");
        QTest::newRow("empty ledger") << false;
        QTest::newRow("unrelated transfer") << true;
    }
    void deleteUnusedAfterIncomeToggle() {
        QFETCH(bool, unresolvedTransfer);
        QTemporaryDir dir;
        ImportModel model(storage::document_gateway());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("workflow",&model);
        engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        run(model,"create",{{"path",dir.filePath("doc")},{"protected",false},{"name","Main"},{"currency","CAD"}});
        if(unresolvedTransfer) {
            run(model,"create_account",{{"id","2"},{"name","Spare"},{"currency","USD"},{"date","2026-01-01"}});
            run(model,"select_account",{{"id","1"}});
            QFile file(dir.filePath("synthetic.qif"));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("D1/1/2026\nT-10.00\nPSynthetic\nL[Spare]\n^\n");
            file.close();
            run(model,"import",{{"path",file.fileName()},{"profile","DMY"}});
            QVERIFY(!model.state().value("reviewQuestions").toList().empty());
        }
        QVERIFY(click(window,"categoryNavigation"));
        wait(model);
        const auto id=createCategory(model,window,"Secret Stuff");
        QVERIFY(!id.isEmpty());
        const auto category=[&] {return model.state().value("categoryById").toMap().value(id).toMap();};
        QCOMPARE(category().value("name").toString(),"Secret Stuff");
        QVERIFY(!category().value("income").toBool());
        const auto checkbox="categoryIncome_"+id;
        for(const bool income:{true,false}) {
            QTRY_VERIFY(object(window,checkbox));
            QVERIFY(pointer(window,window,checkbox));
            wait(model);
            QCOMPARE(category().value("income").toBool(),income);
        }
        menu(model,window,id,"deleteCategory");
        wait(model);
        QTRY_VERIFY(category().value("deleted").toBool());
        QVERIFY(!catalogNames(window).contains("Secret Stuff"));
    }
    void correctImportedTransfer() {
        QTemporaryDir dir;ImportModel model(storage::document_gateway());QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("workflow",&model);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        run(model,"create",{{"path",dir.filePath("doc")},{"protected",false},{"name","Main"},{"currency","CAD"}});
        run(model,"create_account",{{"id","2"},{"name","Spare"},{"currency","USD"},{"date","2026-01-01"}});
        run(model,"select_account",{{"id","1"}});
        QFile file(dir.filePath("synthetic.qif"));QVERIFY(file.open(QIODevice::WriteOnly));file.write("D1/1/2026\nT-10.00\nPSynthetic\nL[Spare]\n^\n");file.close();
        run(model,"import",{{"path",file.fileName()},{"profile","DMY"}});
        const auto questions=model.state().value("reviewQuestions").toList();QVERIFY(!questions.empty());
        const auto question=questions.front().toMap();QCOMPARE(question.value("kind").toString(),"correction");
        // Inspect must open the relevant editor in the ledger.
        root->setProperty("editorClosed",true);
        QVERIFY(click(root,"reviewNavigation"));wait(model);QTRY_VERIFY(object(root,"reviewIssue_inspect"));
        QVERIFY(click(root,"reviewIssue_inspect"));wait(model);
        QCOMPARE(root->property("currentPage").toString(),"ledger");
        QVERIFY(!root->property("editorClosed").toBool());QTRY_VERIFY(object(root,"editorScroll")->property("visible").toBool());
        QCOMPARE(selected(model).value("ordinal"),question.value("ordinal"));QCOMPARE(selected(model).value("batch"),question.value("batch"));
        QVERIFY(QMetaObject::invokeMethod(root,"openCategoryPicker",Q_ARG(QVariant,0)));QVERIFY(click(root,"chooseUncategorized"));wait(model);
        QVERIFY(model.state().value("reviewQuestions").toList().empty());
        QCOMPARE(selected(model).value("draft").toMap().value("splits").toList().front().toMap().value("category").toString(),QString());
    }
    void deletionConfirmations() {
        QTemporaryDir dir;ImportModel model(storage::document_gateway());QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("workflow",&model);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        run(model,"create",{{"path",dir.filePath("doc")},{"protected",false},{"name","Main"},{"currency","CAD"}});
        QVERIFY(click(root,"categoryNavigation"));wait(model);const auto used=createCategory(model,root,"Deletion example");
        QFile file(dir.filePath("synthetic.qif"));QVERIFY(file.open(QIODevice::WriteOnly));file.write("D1/1/2026\nT-10.00\nPSynthetic\n^\n");file.close();
        run(model,"import",{{"path",file.fileName()},{"profile","DMY"}});
        QVERIFY(QMetaObject::invokeMethod(root,"openCategoryPicker",Q_ARG(QVariant,0)));
        QVERIFY(edit(root,"categoryPickerSearch","Deletion example"));QVERIFY(QMetaObject::invokeMethod(object(root,"categoryPickerSearch"),"accepted"));wait(model);
        QCOMPARE(selected(model).value("draft").toMap().value("splits").toList().front().toMap().value("categoryId").toString(),used);
        QVERIFY(QMetaObject::invokeMethod(root,"openCategoryPicker",Q_ARG(QVariant,0)));QVERIFY(click(root,"chooseUncategorized"));wait(model);
        QVERIFY(click(root,"categoryNavigation"));wait(model);menu(model,root,used,"deleteCategory");wait(model);
        auto* dialog=object(root,"deleteCategoryDialog");QVERIFY(dialog);QTRY_VERIFY(dialog->property("visible").toBool());
        QVERIFY(model.state().value("canUndoAction").toBool());QVERIFY(!model.state().value("categoryById").toMap().value(used).toMap().value("deleted").toBool());
        QVERIFY(QMetaObject::invokeMethod(dialog,"reject"));wait(model);QVERIFY(model.state().value("canUndoAction").toBool());
        menu(model,root,used,"deleteCategory");wait(model);QTRY_VERIFY(dialog->property("visible").toBool());
        if(qEnvironmentVariableIsSet("ISPENTIT_DELETION_SCREENSHOT")){QTest::qWait(100);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_DELETION_SCREENSHOT")));}
        QVERIFY(QMetaObject::invokeMethod(dialog,"accept"));wait(model);QVERIFY(!model.state().value("canUndoAction").toBool());QVERIFY(model.state().value("categoryById").toMap().value(used).toMap().value("deleted").toBool());
        run(model,"create_account",{{"id","2"},{"name","Empty"},{"currency","CAD"},{"date","2026-01-01"}});
        run(model,"correct_opening",{{"operation",model.newIdentity()},{"date","2026-01-01"},{"amount","1.00"}});
        run(model,"correct_opening",{{"operation",model.newIdentity()},{"date","2026-01-01"},{"amount","0.00"}});
        run(model,"preview_account_deletion");auto* accountDialog=object(root,"deleteAccountDialog");QTRY_VERIFY(accountDialog->property("visible").toBool());QVERIFY(model.state().value("accountDeletionClearsHistory").toBool());
        auto* cancelAccount=qobject_cast<QQuickItem*>(object(root,"cancelDeleteAccount"));auto* confirmAccount=qobject_cast<QQuickItem*>(object(root,"confirmDeleteAccount"));
        auto* accountSurface=accountDialog->property("background").value<QQuickItem*>();
        QTRY_VERIFY(cancelAccount && cancelAccount->isVisible() && confirmAccount && confirmAccount->isVisible() && accountSurface);
        const auto accountWidth=accountDialog->property("width").toReal();
        QVERIFY(accountWidth<=520);QVERIFY(cancelAccount->width()>=80 && cancelAccount->width()<=180);QVERIFY(confirmAccount->width()>=80 && confirmAccount->width()<=180);
        QVERIFY(qAbs(cancelAccount->width()-confirmAccount->width())<80);
        const auto cancelLeft=cancelAccount->mapToItem(accountSurface,QPointF(0,0)).x();
        const auto confirmLeft=confirmAccount->mapToItem(accountSurface,QPointF(0,0)).x();
        const auto rightEdge=qMax(cancelAccount->mapToItem(accountSurface,QPointF(cancelAccount->width(),0)).x(),confirmAccount->mapToItem(accountSurface,QPointF(confirmAccount->width(),0)).x());
        const auto leftEdge=qMin(cancelLeft,confirmLeft);
        const auto innerLeft=cancelLeft<confirmLeft?confirmLeft:cancelLeft;
        const auto innerRight=cancelLeft<confirmLeft?cancelLeft+cancelAccount->width():confirmLeft+confirmAccount->width();
        QVERIFY(rightEdge>accountWidth-36);QVERIFY(leftEdge>accountWidth*0.3);
        QVERIFY(qAbs(innerLeft-innerRight-8)<2);QVERIFY(cancelAccount->width()<accountWidth*0.4);
        QVERIFY(click(root,"cancelDeleteAccount"));wait(model);QVERIFY(model.state().value("canUndoAction").toBool());
        run(model,"preview_account_deletion");QTRY_VERIFY(accountDialog->property("visible").toBool());QVERIFY(click(root,"confirmDeleteAccount"));wait(model);
        QVERIFY(!model.state().value("canUndoAction").toBool());QCOMPARE(model.state().value("accountId").toString(),"1");
    }
    void singleDraftRefresh() {
        QTemporaryDir dir;ImportModel model(storage::document_gateway());
        run(model,"create",{{"path",dir.filePath("doc")},{"protected",false},{"name","Checking"},{"currency","CAD"},{"defaultCategories",true}});
        run(model,"opening",{{"date","2025-12-01"},{"amount","0.00"}});
        QFile file(dir.filePath("synthetic.qif"));QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("D1/1/2026\nT-10\nPOne\n^\nD1/1/2026\nT-20\nPTwo\n^\nD2/1/2026\nT-30\nPThree\n^\n");file.close();
        run(model,"import",{{"path",file.fileName()},{"profile","DMY"}});
        const auto state=model.state();
        const auto batch=state.value("pending").toMap().value("id").toString();
        const auto category=state.value("categories").toList().first().toMap();
        const auto id=[&](int ordinal){return QVariantMap{{"batch",batch},{"ordinal",ordinal}};};
        const auto record=[&](int ordinal){return model.rowRecord(model.occurrenceIndex(batch,ordinal));};
        const auto assign=[&](const QString& name){
            run(model,"release_transfer_batch",{{"category",name},{"allocation","source-0"},{"sequence",model.state().value("transferSequence")}});
        };
        const auto memo=[&](const QString& value){
            auto edit=selected(model).value("draft").toMap();edit["memo"]=value;edit["memoTouched"]=true;
            run(model,"save",edit);
        };
        const auto first=record(0),second=record(1);
        run(model,"inspect",id(0));
        QSignalSpy resets(&model,&QAbstractItemModel::modelReset),changes(&model,&QAbstractItemModel::dataChanged);
        assign(category.value("id").toString());
        QCOMPARE(changes.size(),1);
        QCOMPARE(changes.first()[0].value<QModelIndex>().row(),model.occurrenceIndex(batch,0));
        QCOMPARE(changes.first()[1].value<QModelIndex>(),changes.first()[0].value<QModelIndex>());
        QCOMPARE(record(0).value("category"),category.value("path"));
        QCOMPARE(record(0).value("balance"),first.value("balance"));
        QCOMPARE(record(1),second);
        run(model,"inspect",id(0));memo("FindThisMemo");
        QCOMPARE(record(0).value("memo").toString(),"FindThisMemo");
        QCOMPARE(changes.size(),2);
        run(model,"set_memo_selection",{{"account",state.value("accountId")},{"generation",model.state().value("ledgerEditGeneration")},
            {"selected",QVariantList{id(0)}},{"memo","NewMemo"},{"overwriteMemo",true}});
        QCOMPARE(record(0).value("memo").toString(),"NewMemo");
        QCOMPARE(changes.size(),3);
        if(state.value("rulesSupported").toBool()){
            QVariantMap rule{{"id",model.newIdentity()},{"enabled",true},{"label","Test rule"},{"scope","transaction"},
                             {"input","payee"},{"expression","^Two$"},{"categoryId",category.value("id")}};
            run(model,"rules_save",{{"rules",QVariantList{rule}},{"rule",rule.value("id")},{"apply",true},{"allAccounts",true}});
            QCOMPARE(record(1).value("category"),category.value("path"));
            QCOMPARE(record(1).value("balance"),second.value("balance"));
            QCOMPARE(changes.size(),4);
        }
        QCOMPARE(resets.size(),0);
        for(const auto key:{"balance","accounts","projected","committed","withdrawals","deposits","newTransactions"})
            QCOMPARE(model.state().value(key),state.value(key));
        run(model,"query",{{"filter","NewMemo"}});QCOMPARE(model.rowCount(),1);
        run(model,"inspect",id(0));memo("Gone");
        QCOMPARE(model.rowCount(),0);
        run(model,"query",{{"sort",2}});
        run(model,"inspect",id(0));assign("");
        QCOMPARE(record(0).value("category").toString(),"Uncategorized");
        QVERIFY(model.occurrenceIndex(batch,0)<model.occurrenceIndex(batch,2));
        for(int i=1;i<model.rowCount();++i)
            QVERIFY(model.rowRecord(i-1).value("category").toString()<=model.rowRecord(i).value("category").toString());
        QCOMPARE(record(0).value("memo").toString(),"Gone");
        QCOMPARE(record(0).value("balance"),first.value("balance"));
        run(model,"query",{{"sort",0}});
        const auto rename=[&](const QString& name){
            run(model,"rename_payee_selection",{{"account",state.value("accountId")},{"generation",model.state().value("ledgerEditGeneration")},
                {"selected",QVariantList{id(0)}},{"payee",name}});
        };
        run(model,"inspect",id(0));resets.clear();changes.clear();
        auto payeeEdit=selected(model).value("draft").toMap();
        payeeEdit["payee"]="Edited merchant";payeeEdit["payeeTouched"]=true;
        run(model,"save",payeeEdit);
        QCOMPARE(record(0).value("payee").toString(),"Edited merchant");
        QCOMPARE(changes.size(),1);
        rename("Zulu");
        QCOMPARE(resets.size(),0);
        QCOMPARE(changes.size(),2);
        QCOMPARE(changes.last()[0].value<QModelIndex>().row(),model.occurrenceIndex(batch,0));
        QCOMPARE(record(0).value("payee").toString(),"Zulu");
        run(model,"query",{{"sort",1}});
        QCOMPARE(model.occurrenceIndex(batch,0),model.rowCount()-1);
        rename("Alpha");
        QCOMPARE(model.occurrenceIndex(batch,0),0);
        QCOMPARE(record(0).value("balance"),first.value("balance"));
        run(model,"query",{{"filter","Alpha"}});
        QCOMPARE(model.rowCount(),1);
        rename("Changed again");
        QCOMPARE(model.rowCount(),0);
        run(model,"query",{{"sort",0}});
        QCOMPARE(record(0).value("payee").toString(),"Changed again");
        QCOMPARE(record(0).value("balance"),first.value("balance"));
        run(model,"inspect",id(0));resets.clear();
        auto edit=selected(model).value("draft").toMap();
        edit["date"]="2026-01-04";edit["memo"]="Moved";run(model,"save",edit);
        QCOMPARE(resets.size(),1);
        QCOMPARE(model.occurrenceIndex(batch,0),model.rowCount()-1);
        QCOMPARE(record(0).value("balance"),model.state().value("balance"));
        const auto saved=record(0);
        run(model,"close");run(model,"open",{{"path",dir.filePath("doc")}});
        QCOMPARE(record(0),saved);
    }
    void incomeRefreshWorkload() {
        QTemporaryDir dir;ImportModel model(storage::document_gateway());QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("workflow",&model);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        run(model,"create",{{"path",dir.filePath("doc")},{"protected",false},{"name","Workload"},{"currency","CAD"}});
        QVERIFY(click(root,"categoryNavigation"));wait(model);
        const auto target=createCategory(model,root,"Alpha");createCategory(model,root,"Zulu");
        QFile file(dir.filePath("synthetic.qif"));QVERIFY(file.open(QIODevice::WriteOnly));
        for(int i=0;i<4000;++i)file.write(("D1/1/2026\nT-"+QByteArray::number(i+1)+".00\nPSynthetic "+QByteArray::number(i)+"\n^\n"));file.close();
        run(model,"import",{{"path",file.fileName()},{"profile","DMY"}});
        QVERIFY(click(root,"categoryNavigation"));wait(model);QVERIFY(click(root,"categorySortAscending"));
        const auto review=model.state().value("reviewQuestions");const auto balances=model.state().value("accounts");
        QSignalSpy resets(&model,&QAbstractItemModel::modelReset);QSignalSpy completed(&model,&ImportModel::completed);
        QElapsedTimer timer;timer.start();QVERIFY(pointer(window,root,"categoryIncome_"+target));
        QVERIFY(model.busy());QCOMPARE(object(root,"categoryIncome_"+target)->property("checkState").toInt(),int(Qt::PartiallyChecked));
        wait(model);QTRY_VERIFY(!root->property("categorySaving").toBool());
        qInfo()<<"Income 4000 pending rows:"<<timer.elapsed()<<"ms; ledger resets:"<<resets.size()<<"commands:"<<completed.size();
        QCOMPARE(resets.size(),0);QCOMPARE(completed.size(),1);QCOMPARE(completed.front().front().toString(),QString("apply_category"));
        QCOMPARE(catalogNames(root),QStringList({"Zulu","Alpha"}));
        QCOMPARE(object(root,"categoryIncome_"+target)->property("checkState").toInt(),int(Qt::Checked));
        QCOMPARE(model.state().value("reviewGeneration"),model.state().value("ledgerEditGeneration"));
        QCOMPARE(model.state().value("rollback").toMap().value("token"),model.state().value("ledgerEditGeneration"));
        QCOMPARE(model.state().value("reviewQuestions"),review);QCOMPARE(model.state().value("accounts"),balances);
    }
    void incomeSorting() {
        QTemporaryDir dir;ImportModel model(storage::document_gateway());QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("workflow",&model);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        run(model,"create",{{"path",dir.filePath("doc")},{"protected",false},{"name","Account"},{"currency","CAD"}});
        QVERIFY(click(root,"categoryNavigation"));wait(model);
        const auto z=createCategory(model,root,"Zulu");const auto a=createCategory(model,root,"Alpha");const auto m=createCategory(model,root,"Middle");
        QVERIFY(pointer(window,root,"categoryIncome_"+a));wait(model);
        QTRY_VERIFY(!root->property("categorySaving").toBool());checkSelected(root,a);
        // Flagging a visit addition immediately removes that row's bottom-placement exception.
        QVERIFY(!root->property("categoryVisitAdditions").value<QJSValue>().toVariant().toList().contains(a));
        QVERIFY(click(root,"categorySortAscending"));QCOMPARE(catalogNames(root),QStringList({"Middle","Zulu","Alpha"}));
        if(qEnvironmentVariableIsSet("ISPENTIT_INCOME_CATEGORY_SCREENSHOT")){QTest::qWait(100);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_INCOME_CATEGORY_SCREENSHOT")));}
        QVERIFY(catalogRows(root).last().toMap().value("account").toBool());
        QVERIFY(click(root,"categorySortDescending"));QCOMPARE(catalogNames(root),QStringList({"Zulu","Middle","Alpha"}));
        QVERIFY(click(root,"categorySortAdded"));QCOMPARE(catalogNames(root),QStringList({"Zulu","Middle","Alpha"}));
        const auto choices=root->property("ledgerCategoryChoices").value<QJSValue>().toVariant().toList();
        QCOMPARE(choices[1].toMap().value("id").toString(),m);QCOMPARE(choices[2].toMap().value("id").toString(),z);QCOMPARE(choices[3].toMap().value("id").toString(),a);
        QVERIFY(pointer(window,root,"categoryIncome_"+a));wait(model);QTRY_VERIFY(!root->property("categorySaving").toBool());
        QVERIFY(click(root,"categorySortAscending"));QCOMPARE(catalogNames(root),QStringList({"Alpha","Middle","Zulu"}));
    }
    void openingRowEditing() {
        QTemporaryDir dir;ImportModel model(storage::document_gateway());QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("workflow",&model);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        run(model,"create",{{"path",dir.path()+"/document"},{"protected",false},{"name","Opening edit"},{"currency","CAD"}});
        QVERIFY(!object(root,"openingSetup"));
        QTRY_VERIFY(object(root,"ledgerRow_0"));
        auto* row=qobject_cast<QQuickItem*>(object(root,"ledgerRow_0"));
        QTest::mouseDClick(window,Qt::LeftButton,Qt::NoModifier,row->mapToScene(QPointF(150,16)).toPoint());
        QTRY_VERIFY(object(root,"correctOpeningDialog")->property("visible").toBool());
        QVERIFY(edit(root,"correctOpeningDate","2026-01-01"));
        QVERIFY(edit(root,"correctOpeningAmount","25.00"));
        QVERIFY(QMetaObject::invokeMethod(object(root,"correctOpeningDialog"),"accept"));wait(model);
        QCOMPARE(model.state().value("opening").toString(),QString("25.00"));
        const auto operation=model.state().value("undoableAccountOperation").toString();QVERIFY(!operation.isEmpty());
        run(model,"undo_account",{{"operation",model.newIdentity()},{"undoOf",operation}});
        QCOMPARE(model.state().value("opening").toString(),QString("0.00"));
        QFile file(dir.path()+"/source.qif");QVERIFY(file.open(QIODevice::WriteOnly));file.write("D1/1/2026\nT-10\nPOpening test\n^\n");file.close();
        run(model,"import",{{"path",file.fileName()},{"profile","DMY"}});
        QCOMPARE(model.state().value("reviewCount").toInt(),0);run(model,"commit");
        QVERIFY(QMetaObject::invokeMethod(root,"editOpening"));
        QTRY_VERIFY(object(root,"correctOpeningDialog")->property("visible").toBool());
        QVERIFY(edit(root,"correctOpeningDate","2026-01-01"));QVERIFY(edit(root,"correctOpeningAmount","50.00"));
        QVERIFY(QMetaObject::invokeMethod(object(root,"correctOpeningDialog"),"accept"));wait(model);
        QCOMPARE(model.state().value("opening").toString(),QString("50.00"));
        run(model,"close");
    }
    void inlineCategoryCompletion() {
        QTemporaryDir dir;ImportModel model(storage::document_gateway());QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("workflow",&model);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        run(model,"create",{{"path",dir.path()+"/document"},{"protected",false},{"name","Completion"},{"currency","CAD"}});
        QVERIFY(click(root,"categoryNavigation"));wait(model);QTest::qWait(50);
        const auto gas=createCategory(model,root,"Auto: Gas");
        const auto parking=createCategory(model,root,"Auto: Parking");
        createCategory(model,root,"Utils: Electricity, Gas & Heating");
        for(int i=0;i<12;++i)createCategory(model,root,QString("Synthetic %1").arg(i,2,10,QChar('0')));
        QVERIFY(click(root,"accountNavigation"));
        QFile file(dir.path()+"/source.qif");QVERIFY(file.open(QIODevice::WriteOnly));file.write("D1/1/2026\nT-10\nPSynthetic completion\n^\n");file.close();
        run(model,"import",{{"path",file.fileName()},{"profile","DMY"}});
        auto field=[&](const char* name){return qobject_cast<QQuickItem*>(object(root,name));};
        auto category=[&](){return field("splitCategory_0");};
        auto assigned=[&](){return selected(model).value("draft").toMap().value("splits").toList().front().toMap().value("categoryId").toString();};
        QVERIFY(category());QCOMPARE(category()->property("text").toString(),QString());
        QTRY_VERIFY(category()->width()>=root->property("categorySelectorWidth").toDouble()-1);
        field("durableDate")->forceActiveFocus();QTest::keyClick(window,Qt::Key_Tab);QVERIFY(field("durablePayee")->hasActiveFocus());
        QTest::keyClick(window,Qt::Key_Tab);QVERIFY(field("durableTotal")->hasActiveFocus());
        QTRY_COMPARE(field("durableTotal")->property("selectedText").toString(),field("durableTotal")->property("text").toString());
        QVERIFY(!field("durableTotal")->property("text").toString().isEmpty());
        QTest::keyClick(window,Qt::Key_Tab);QVERIFY(category()->hasActiveFocus());
        QVERIFY(category()->findChild<QObject*>("categoryDropdown_0"));QTRY_VERIFY(category()->findChild<QObject*>("categoryDropdown_0")->property("visible").toBool());
        auto* uncategorizedChoice=object(root,"inlineCategoryChoice_uncategorized");QVERIFY(uncategorizedChoice);
        QCOMPARE(uncategorizedChoice->property("height").toReal(),category()->property("choiceRowHeight").toReal());
        QVERIFY(uncategorizedChoice->property("height").toReal()<28);
        QVERIFY(category()->findChild<QObject*>("categoryDropdown_0")->property("height").toReal()<=280);
        QCOMPARE(object(root,"categoryMatches_0")->property("count").toInt(),16);
        QVERIFY(object(root,"categoryDropdownScrollBar")->property("interactive").toBool());
        QTest::qWait(50);auto* bar=qobject_cast<QQuickItem*>(object(root,"categoryDropdownScrollBar"));QVERIFY(bar);
        QVERIFY(bar->property("size").toDouble()<1.0);
        const auto thumb=bar->mapToScene(QPointF(bar->width()/2,bar->height()*bar->property("size").toDouble()/2)).toPoint();
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,thumb);
        QTest::mouseMove(window,thumb+QPoint(0,80));QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,thumb+QPoint(0,80));
        QVERIFY(object(root,"categoryMatches_0")->property("contentY").toDouble()>0);

        for(auto key:{Qt::Key_A,Qt::Key_U,Qt::Key_T,Qt::Key_O})QTest::keyClick(window,key,Qt::ShiftModifier);QCOMPARE(object(root,"categoryMatches_0")->property("count").toInt(),2);
        QCOMPARE(object(root,"categoryMatches_0")->property("currentIndex").toInt(),0);
        if(qEnvironmentVariableIsSet("ISPENTIT_INLINE_CATEGORY_SCREENSHOT")){
            category()->setProperty("text","Utils: Electricity, Gas & Heating");QVERIFY(QMetaObject::invokeMethod(category(),"textEdited"));
            QTest::qWait(100);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_INLINE_CATEGORY_SCREENSHOT")));
            window->resize(720,700);QTest::qWait(100);QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_INLINE_CATEGORY_SCREENSHOT")+".narrow.png"));
            window->resize(1440,850);category()->setProperty("text","AUTO");QVERIFY(QMetaObject::invokeMethod(category(),"textEdited"));QTest::qWait(100);
        }
        QTest::keyClick(window,Qt::Key_Down);QTest::keyClick(window,Qt::Key_Return);wait(model);
        QTRY_COMPARE(assigned(),parking);QTRY_VERIFY(field("durableMemo")->hasActiveFocus());
        QCOMPARE(category()->property("text").toString(),QString("Auto: Parking"));
        QTest::keyClick(window,Qt::Key_Backtab);QVERIFY(category()->hasActiveFocus());
        QTRY_COMPARE(category()->property("selectedText").toString(),QString("Auto: Parking"));
        const auto parkingId=assigned();
        QTest::keyClick(window,Qt::Key_Tab);
        QTRY_VERIFY(field("durableMemo")->hasActiveFocus());
        QCOMPARE(assigned(),parkingId);
        QVERIFY(!root->property("dirty").toBool());
        QTest::keyClick(window,Qt::Key_Backtab);QVERIFY(category()->hasActiveFocus());
        QTRY_COMPARE(category()->property("selectedText").toString(),QString("Auto: Parking"));
        category()->setProperty("text","auto: gAs");QVERIFY(QMetaObject::invokeMethod(category(),"textEdited"));
        QCOMPARE(object(root,"categoryMatches_0")->property("count").toInt(),1);
        QTest::keyClick(window,Qt::Key_Tab);wait(model);QTRY_COMPARE(assigned(),gas);QTRY_VERIFY(field("durableMemo")->hasActiveFocus());
        QTest::keyClick(window,Qt::Key_Backtab);QTest::keyClick(window,Qt::Key_Backtab);QVERIFY(field("durableTotal")->hasActiveFocus());
        QTest::keyClick(window,Qt::Key_Backtab);QVERIFY(field("durablePayee")->hasActiveFocus());
        QTest::keyClick(window,Qt::Key_Backtab);QVERIFY(field("durableDate")->hasActiveFocus());
        category()->forceActiveFocus();category()->setProperty("text","no such category");QVERIFY(QMetaObject::invokeMethod(category(),"textEdited"));
        QCOMPARE(object(root,"categoryMatches_0")->property("count").toInt(),0);
        QTest::keyClick(window,Qt::Key_Return);QVERIFY(category()->hasActiveFocus());QCOMPARE(assigned(),gas);QVERIFY(!model.busy());
        QTest::keyClick(window,Qt::Key_Escape);QCOMPARE(category()->property("text").toString(),QString("Auto: Gas"));
        category()->setProperty("text","no such category");QVERIFY(QMetaObject::invokeMethod(category(),"textEdited"));
        QTest::keyClick(window,Qt::Key_Tab);
        QTRY_VERIFY(field("durableMemo")->hasActiveFocus());
        QCOMPARE(category()->property("text").toString(),QString("Auto: Gas"));
        QCOMPARE(assigned(),gas);
        QVERIFY(!root->property("dirty").toBool());
        QTest::keyClick(window,Qt::Key_Backtab);QVERIFY(category()->hasActiveFocus());
        category()->setProperty("text","");QVERIFY(QMetaObject::invokeMethod(category(),"textEdited"));
        QTest::keyClick(window,Qt::Key_Tab);wait(model);QTRY_VERIFY(assigned().isEmpty());QTRY_VERIFY(field("durableMemo")->hasActiveFocus());
        QCOMPARE(category()->property("text").toString(),QString());
        QVERIFY(QMetaObject::invokeMethod(root,"undoEdit"));wait(model);QTRY_COMPARE(assigned(),gas);
        QTRY_VERIFY(field("durableMemo")->hasActiveFocus());QTest::qWait(50);category()->forceActiveFocus();category()->setProperty("text","Parking");QVERIFY(QMetaObject::invokeMethod(category(),"textEdited"));
        QTest::qWait(50);QVERIFY(pointer(window,root,"inlineCategoryChoice_"+parking));wait(model);QTRY_COMPARE(assigned(),parking);
        QVERIFY(file.open(QIODevice::WriteOnly|QIODevice::Truncate));file.write("D2/1/2026\nT-10\nPSynthetic splits\nS\n$-5\nS\n$-5\n^\n");file.close();
        run(model,"import",{{"path",file.fileName()},{"profile","DMY"}});
        QVERIFY(field("splitCategory_1"));field("splitCategory_1")->forceActiveFocus();
        QVERIFY(edit(root,"splitCategory_1","Gas"));QTest::keyClick(window,Qt::Key_Tab);wait(model);
        QTRY_VERIFY(field("editSplitMemo_1")->hasActiveFocus());
        QCOMPARE(selected(model).value("draft").toMap().value("splits").toList().last().toMap().value("categoryId").toString(),gas);
        QTest::keyClick(window,Qt::Key_Backtab);QVERIFY(field("splitCategory_1")->hasActiveFocus());
        QTest::keyClick(window,Qt::Key_Backtab);QVERIFY(field("editSplitAmount_0")->hasActiveFocus());
        QTRY_COMPARE(field("editSplitAmount_0")->property("selectedText").toString(),field("editSplitAmount_0")->property("text").toString());
        QVERIFY(!field("editSplitAmount_0")->property("text").toString().isEmpty());


    }
    void catalogPickerCurrentNamesAndArchive() {
        QTemporaryDir dir;ImportModel model(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&model);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);QVERIFY(QTest::qWaitForWindowExposed(window));
        const auto path=dir.path()+"/document";run(model,"create",{{"path",path},{"protected",false},{"name","Synthetic categories"},{"currency","CAD"}});
        QVERIFY(model.state().value("categoriesSupported").toBool());QVERIFY(model.state().value("categories").toList().isEmpty());QCOMPARE(model.state().value("accountCategories").toList().size(),1);
        window->requestActivate();QTest::qWait(100);QVERIFY(pointer(window,root,"categoryNavigation"));QTRY_COMPARE(root->property("currentPage").toString(),"categories");wait(model);
        QVERIFY(catalogRows(root).front().toMap().value("account").toBool());
        auto* accountList=qobject_cast<QQuickItem*>(object(root,"catalogList"));QVERIFY(accountList);
        QTest::mouseClick(window,Qt::RightButton,Qt::NoModifier,accountList->mapToScene(QPointF(40,15)).toPoint());
        QTRY_VERIFY(object(root,"categoryContextMenu")->property("visible").toBool());
        QVERIFY(!object(root,"renameCategory")->property("enabled").toBool());QVERIFY(!object(root,"archiveCategory")->property("enabled").toBool());QVERIFY(!object(root,"deleteCategory")->property("enabled").toBool());
        auto* theme=object(root,"applicationTheme");QVERIFY(theme);
        auto* renameText=object(root,"renameCategory")->property("contentItem").value<QObject*>();QVERIFY(renameText);
        QCOMPARE(renameText->property("color"),theme->property("disabled"));
        QVERIFY(QMetaObject::invokeMethod(object(root,"categoryContextMenu"),"close"));
        const auto group=createCategory(model,root,"Auto");QVERIFY(!group.isEmpty());
        const auto leaf=createCategory(model,root,"Auto: Parking");QVERIFY(!leaf.isEmpty());
        QVERIFY(model.categoryNameMatches("Auto: Parking","auto: parking"));QVERIFY(model.categoryNameMatches("Auto: Parking","AUTO",true));QVERIFY(!model.categoryNameMatches("Automobile","Auto",true));
        QVERIFY(click(root,"accountNavigation"));
        QFile file(dir.path()+"/source.qif");QVERIFY(file.open(QIODevice::WriteOnly));const QByteArray bytes="D1/1/2026\nT-10\nPSynthetic parking\nLLegacy:Transport\n^\n";QCOMPARE(file.write(bytes),bytes.size());file.close();
        run(model,"import",{{"path",file.fileName()},{"profile","DMY"}});const auto occurrence=model.rowIdentity(model.selectedRowIndex());
        auto allocation=selected(model).value("draft").toMap().value("splits").toList().front().toMap();const auto allocationId=allocation.value("allocationId").toString();QVERIFY(!allocationId.isEmpty());
        QCOMPARE(allocation.value("categoryDisplay").toString(),"Legacy: Transport");
        QVERIFY(QMetaObject::invokeMethod(root,"openCategoryPicker",Q_ARG(QVariant,0)));QVERIFY(click(root,"chooseUncategorized"));wait(model);
        QCOMPARE(selected(model).value("draft").toMap().value("splits").toList().front().toMap().value("categoryDisplay").toString(),"Uncategorized");
        QVERIFY(QMetaObject::invokeMethod(root,"openCategoryPicker",Q_ARG(QVariant,0)));QVERIFY(edit(root,"unmappedCategoryText","Explicit review label"));QVERIFY(click(root,"chooseUnmapped"));wait(model);
        QCOMPARE(selected(model).value("draft").toMap().value("splits").toList().front().toMap().value("categoryDisplay").toString(),"Unmapped: Explicit review label");
        QVERIFY(QMetaObject::invokeMethod(root,"openCategoryPicker",Q_ARG(QVariant,0)));QTest::qWait(100);if(qEnvironmentVariableIsSet("ISPENTIT_CATEGORY_PICKER_SCREENSHOT"))QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_CATEGORY_PICKER_SCREENSHOT")));QVERIFY(object(root,"pickCategory_"+group));QVERIFY(object(root,"pickCategory_"+group)->property("enabled").toBool());
        QVERIFY(edit(root,"categoryPickerSearch","auto: parking"));QVERIFY(QMetaObject::invokeMethod(object(root,"categoryPickerSearch"),"accepted"));wait(model);
        allocation=selected(model).value("draft").toMap().value("splits").toList().front().toMap();QCOMPARE(allocation.value("categoryId").toString(),leaf);QCOMPARE(allocation.value("allocationId").toString(),allocationId);
        run(model,"opening",{{"date","2026-01-01"},{"amount","0.00"}});run(model,"commit");
        QVERIFY(click(root,"categoryNavigation"));wait(model);menu(model,root,leaf,"renameCategory");QTest::qWait(30);QVERIFY(edit(root,"categoryName","Transport: Parking"));applyCategory(model,root);
        QVERIFY(click(root,"accountNavigation"));run(model,"query",{{"filter","Transport: Parking"},{"projected",false}});QCOMPARE(model.rowCount(),1);
        QCOMPARE(model.data(model.index(0,0),Qt::UserRole).toMap().value("category").toString(),"Transport: Parking");run(model,"inspect",occurrence);QVERIFY(selected(model).value("source").toString().contains("LLegacy:Transport"));
        allocation=selected(model).value("draft").toMap().value("splits").toList().front().toMap();QCOMPARE(allocation.value("category").toString(),"Auto: Parking");QCOMPARE(allocation.value("categoryDisplay").toString(),"Transport: Parking");
        QVERIFY(click(root,"categoryNavigation"));wait(model);menu(model,root,leaf,"archiveCategory");wait(model);
        QVERIFY(!model.state().value("categoryById").toMap().value(leaf).toMap().value("assignable").toBool());
        QVERIFY(click(root,"accountNavigation"));run(model,"inspect",occurrence);QVERIFY(edit(root,"durablePayee","Edited payee, retained category"));QVERIFY(QMetaObject::invokeMethod(object(root,"durablePayee"),"accepted"));wait(model);
        allocation=selected(model).value("draft").toMap().value("splits").toList().front().toMap();QCOMPARE(allocation.value("categoryId").toString(),leaf);QCOMPARE(allocation.value("allocationId").toString(),allocationId);QVERIFY(allocation.value("categoryDisplay").toString().contains("Archived"));QCOMPARE(model.state().value("committed").toString(),"-10.00");
        QVERIFY(click(root,"categoryNavigation"));wait(model);object(root,"showArchivedCategories")->setProperty("checked",true);menu(model,root,leaf,"archiveCategory");wait(model);
        QVERIFY(model.state().value("categoryById").toMap().value(leaf).toMap().value("assignable").toBool());
        menu(model,root,leaf,"renameCategory");QTest::qWait(30);QVERIFY(edit(root,"categoryName","Parking"));applyCategory(model,root);
        QTest::qWait(100);if(qEnvironmentVariableIsSet("ISPENTIT_CATEGORY_SCREENSHOT"))QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_CATEGORY_SCREENSHOT")));
        menu(model,root,leaf,"deleteCategory");wait(model,false);QVERIFY(model.error().contains("Transactions use this category",Qt::CaseInsensitive));
        QCOMPARE(object(root,"operationPhase")->property("text").toString(),model.error());
        int visibleErrors=0;
        for(auto* item:root->findChildren<QQuickItem*>())
            if(item->isVisible() && item->property("text").toString()==model.error())++visibleErrors;
        QCOMPARE(visibleErrors,1);
        // Modal validation owns the global error while open; dismissal restores
        // it to the bottom line without clearing the underlying failure.
        const auto error=model.error();
        for(const char* name:{"importAccountMapping","committedChangePreview","mergePreview","bulkDialog","reapplyDialog","closeAuditFailure","linkExclusionDialog","reviewDifference","statusDetails"}) {
            auto* dialog=object(root,name);QVERIFY(dialog);
            QVERIFY(QMetaObject::invokeMethod(dialog,"open"));
            QTRY_VERIFY(dialog->property("visible").toBool());
            QCOMPARE(object(root,"operationPhase")->property("text").toString(),QString());
            int copies=0;for(auto* item:root->findChildren<QQuickItem*>())
                if(item->isVisible() && item->property("text").toString()==error)++copies;
            QCOMPARE(copies,1);
            QVERIFY(QMetaObject::invokeMethod(dialog,"close"));
            QTRY_VERIFY(!dialog->property("visible").toBool());
            QCOMPARE(object(root,"operationPhase")->property("text").toString(),error);
        }
        run(model,"close");run(model,"open",{{"path",path}});run(model,"inspect",occurrence);
        allocation=selected(model).value("draft").toMap().value("splits").toList().front().toMap();QCOMPARE(allocation.value("categoryId").toString(),leaf);QCOMPARE(allocation.value("categoryDisplay").toString(),"Parking");
        run(model,"close");auto gateway=storage::document_gateway();gateway->open(path.toStdString(),std::nullopt);const auto entry=gateway->repository().committed_entry({occurrence.value("batch").toString().toStdString(),static_cast<std::size_t>(occurrence.value("ordinal").toInt())});QCOMPARE(entry.current.draft.transaction.allocations().front().identity,allocationId.toStdString());QVERIFY(entry.current.draft.transaction.allocations().front().source_ordinal==std::optional<std::size_t>(0));
    }
    void explicitSortingAndRetainedSelection() {
        QTemporaryDir dir;const auto path=dir.path()+"/document";QString middle;
        {
            ImportModel model(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&model);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
            run(model,"create",{{"path",path},{"protected",false},{"name","Category sorting"},{"currency","CAD"}});
            run(model,"create_account",{{"id","2"},{"name","Zulu account"},{"currency","CAD"},{"date","2026-01-01"}});
            run(model,"create_account",{{"id","3"},{"name","alpha account"},{"currency","CAD"},{"date","2026-01-01"}});
            QVERIFY(click(root,"categoryNavigation"));wait(model);
            auto checkAccounts=[&]{const auto rows=catalogRows(root);QVERIFY(rows.size()>=3);QStringList names;bool accounts=false;for(const auto& value:rows){const auto row=value.toMap();if(row.value("account").toBool()){accounts=true;names.append(row.value("path").toString());}else QVERIFY(!accounts);}QCOMPARE(names,QStringList({"alpha account","Category sorting","Zulu account"}));};
            QCOMPARE(root->property("categorySort").toString(),"ascending");
            const auto z=createCategory(model,root,"Zulu");const auto a=createCategory(model,root,"alpha");middle=createCategory(model,root,"Middle");checkSelected(root,middle);
            QCOMPARE(catalogNames(root),QStringList({"Zulu","alpha","Middle"}));
            QVERIFY(click(root,"accountNavigation"));wait(model);
            QVERIFY(QMetaObject::invokeMethod(root,"traverseNavigation",Q_ARG(QVariant,-1)));wait(model);
            QCOMPARE(root->property("currentPage").toString(),"categories");QCOMPARE(catalogNames(root),QStringList({"alpha","Middle","Zulu"}));
            QVERIFY(QMetaObject::invokeMethod(root,"traverseNavigation",Q_ARG(QVariant,1)));wait(model);
            QVERIFY(click(root,"categoryNavigation"));wait(model);
            QCOMPARE(catalogNames(root),QStringList({"alpha","Middle","Zulu"}));
            QVERIFY(click(root,"categorySortAscending"));QCOMPARE(catalogNames(root),QStringList({"alpha","Middle","Zulu"}));checkSelected(root,middle);checkAccounts();
            QVERIFY(click(root,"categorySortDescending"));QCOMPARE(catalogNames(root),QStringList({"Zulu","Middle","alpha"}));checkSelected(root,middle);checkAccounts();
            const auto b=createCategory(model,root,"Beta");QCOMPARE(catalogNames(root),QStringList({"Zulu","Middle","alpha","Beta"}));checkSelected(root,b);QCOMPARE(catalogRows(root).last().toMap().value("id").toString(),b);QVERIFY(catalogRows(root)[catalogRows(root).size()-2].toMap().value("account").toBool());QCOMPARE(root->property("categorySort").toString(),"descending");
            QVERIFY(click(root,"categorySortAdded"));QCOMPARE(catalogNames(root),QStringList({"Zulu","alpha","Middle","Beta"}));checkSelected(root,b);checkAccounts();
            // A rename must retain original creation order, even when its spelling changes substantially.
            menu(model,root,z,"renameCategory");QTest::qWait(30);QVERIFY(edit(root,"categoryName","Aardvark"));applyCategory(model,root);QVERIFY(edit(root,"catalogSearch",""));
            QCOMPARE(catalogNames(root),QStringList({"Aardvark","alpha","Middle","Beta"}));checkSelected(root,z);
            for(int i=0;i<24;i++)createCategory(model,root,QString("Extra %1").arg(i,2,10,QChar('0')));
            const auto last=createCategory(model,root,"A new last entry");QCOMPARE(catalogRows(root).last().toMap().value("id").toString(),last);checkSelected(root,last);
            QVERIFY(click(root,"categorySortAscending"));QCOMPARE(catalogRows(root).first().toMap().value("id").toString(),last);checkSelected(root,last);
            QVERIFY(click(root,"categorySortDescending"));QCOMPARE(catalogNames(root).last(),QString("A new last entry"));checkSelected(root,last);checkAccounts();
            QVERIFY(edit(root,"catalogSearch","no match"));const auto filtered=createCategory(model,root,"Visible after save");checkSelected(root,filtered);QCOMPARE(catalogNames(root),QStringList({"Visible after save"}));
            QVERIFY(edit(root,"catalogSearch","alpha"));QCOMPARE(catalogNames(root),QStringList({"alpha"}));
            QCOMPARE(root->property("categorySort").toString(),"descending");
            run(model,"close");
        }
        {
            ImportModel model(storage::document_gateway());run(model,"open",{{"path",path}});QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&model);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();
            QCOMPARE(root->property("categorySort").toString(),"ascending");QVERIFY(click(root,"categoryNavigation"));wait(model);
            QVERIFY(click(root,"categorySortAdded"));QCOMPARE(catalogNames(root)[2],QString("Middle"));QCOMPARE(catalogNames(root).first(),"Aardvark");QCOMPARE(catalogNames(root).last(),"Visible after save");
        }
    }
    void inlineEditingAndScroll() {
        QTemporaryDir dir;ImportModel model(storage::document_gateway());QQmlApplicationEngine engine;engine.rootContext()->setContextProperty("workflow",&model);engine.load(QUrl("qrc:/ispentit/ImportMain.qml"));QVERIFY(!engine.rootObjects().isEmpty());auto* root=engine.rootObjects().first();auto* window=qobject_cast<QQuickWindow*>(root);QVERIFY(window);
        run(model,"create",{{"path",dir.path()+"/document"},{"protected",false},{"name","Synthetic category guards"},{"currency","CAD"},{"defaultCategories",true}});
        QVERIFY(click(root,"categoryNavigation"));wait(model);
        QVERIFY(click(root,"newCategory"));QTest::qWait(50);auto* field=qobject_cast<QQuickItem*>(object(root,"categoryName"));QVERIFY(field);QVERIFY(field->hasActiveFocus());
        QVERIFY(edit(root,"categoryName","Invalid|Name"));applyInvalid(model,root,window);
        QCOMPARE(object(root,"categoryName")->property("text").toString(),"Invalid|Name");QVERIFY(root->property("categoryDirty").toBool());
        QTest::keyClick(window,Qt::Key_Escape);QVERIFY(!root->property("categoryDirty").toBool());
        QVERIFY(click(root,"newCategory"));QTest::qWait(30);QTest::keyClick(window,Qt::Key_Escape);QVERIFY(!root->property("categoryDirty").toBool());
        const auto unused=createCategory(model,root,"Disposable");
        QVERIFY(click(root,"newCategory"));QTest::qWait(30);QVERIFY(edit(root,"categoryName","disposable"));applyInvalid(model,root,window);QTest::keyClick(window,Qt::Key_Escape);
        QVERIFY(edit(root,"catalogSearch","does not match"));QVERIFY(click(root,"newCategory"));QTest::qWait(30);QVERIFY(edit(root,"categoryName","Focus saved"));
        QVERIFY(pointer(window,root,"catalogSearch"));QTest::qWait(50);wait(model);QTRY_VERIFY(!root->property("categoryDirty").toBool());
        QCOMPARE(model.state().value("categorySelected").toMap().value("name").toString(),"Focus saved");
        menu(model,root,unused,"renameCategory");QTest::qWait(30);QVERIFY(edit(root,"categoryName","Discarded rename"));QTest::keyClick(window,Qt::Key_Escape);
        QCOMPARE(model.state().value("categoryById").toMap().value(unused).toMap().value("name").toString(),"Disposable");
        QVERIFY(click(root,"newCategory"));QTest::qWait(30);QVERIFY(pointer(window,root,"catalogSearch"));QTest::qWait(30);QVERIFY(!root->property("categoryDirty").toBool());
        QVERIFY(click(root,"newCategory"));QTest::qWait(30);QVERIFY(edit(root,"categoryName","Invalid|Navigation"));QVERIFY(click(root,"accountNavigation"));wait(model,false);QCOMPARE(root->property("currentPage").toString(),"categories");QTest::qWait(30);QTest::keyClick(window,Qt::Key_Escape);
        QVERIFY(click(root,"newCategory"));QTest::qWait(30);QVERIFY(edit(root,"categoryName","Saved on navigation"));QVERIFY(click(root,"accountNavigation"));wait(model);QTRY_COMPARE(root->property("currentPage").toString(),"ledger");
        QCOMPARE(model.state().value("categorySelected").toMap().value("name").toString(),"Saved on navigation");
        QVERIFY(click(root,"categoryNavigation"));wait(model);
        menu(model,root,unused,"deleteCategory");wait(model);QVERIFY(model.state().value("categoryById").toMap().value(unused).toMap().value("deleted").toBool());
        QVERIFY(object(root,"showArchivedCategories")->setProperty("checked",true));
        QVERIFY(!catalogNames(root).contains("Disposable"));
        QVERIFY(pointer(window,root,"catalogSearchClear"));
        QCOMPARE(object(root,"catalogSearch")->property("text").toString(),QString());
        QVERIFY(object(root,"catalogSearch")->property("activeFocus").toBool());
        QVERIFY(!object(root,"catalogSearchClear")->property("visible").toBool());
        QVERIFY(catalogNames(root).contains("Amazon"));
        QVERIFY(!catalogNames(root).contains("Disposable"));
        QVERIFY(object(root,"showArchivedCategories")->setProperty("checked",false));
        QVERIFY(edit(root,"catalogSearch",""));
        for(int i=0;i<30;i++)createCategory(model,root,QString("Scroll %1").arg(i,2,10,QChar('0')));
        auto* list=object(root,"catalogList");QVERIFY(list->property("height").toDouble()>400);list->setProperty("contentY",0);QTest::qWait(50);
        auto* bar=qobject_cast<QQuickItem*>(object(root,"catalogScrollBar"));QVERIFY(bar);QVERIFY(bar->property("size").toDouble()<1);
        auto* thumb=qvariant_cast<QQuickItem*>(bar->property("contentItem"));QVERIFY(thumb);
        auto start=thumb->mapToScene(QPointF(thumb->width()/2,thumb->height()/2)).toPoint();auto end=start+QPoint(0,120);
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,start);QTest::mouseMove(window,end,50);QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,end);
        QTRY_VERIFY(list->property("contentY").toDouble()>20);
        QVERIFY(!object(root,"categoryUnsavedDialog"));QVERIFY(!object(root,"categoryChangePreview"));
        if(qEnvironmentVariableIsSet("ISPENTIT_CATEGORY_SCREENSHOT"))QVERIFY(window->grabWindow().save(qEnvironmentVariable("ISPENTIT_CATEGORY_SCREENSHOT")));
    }
private:
    void applyInvalid(ImportModel& model,QObject* root,QQuickWindow* window){
        qobject_cast<QQuickItem*>(object(root,"categoryName"))->forceActiveFocus();QTest::keyClick(window,Qt::Key_Return);wait(model,false);QTest::qWait(30);QCOMPARE(object(root,"operationPhase")->property("text").toString(),model.error());
    }

};
int main(int argc,char** argv){QGuiApplication app(argc,argv);app.setFont(QFont("Helvetica Neue",13));applyISpentItControlsStyle();CategoryUiTests tests;return QTest::qExec(&tests,argc,argv);}
#include "category_ui_tests.moc"
