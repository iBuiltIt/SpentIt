#include <algorithm>
#include <exception>
#include <tuple>
#include <QGuiApplication>
#include <QWindow>
#include <QTimer>
#include <ispentit/diagnostics.hpp>
#include "import_model.hpp"
#include "file_exchange_codec.hpp"
#include "report_pdf.hpp"
#include "status_explanation.hpp"
#include <ispentit/import_view.hpp>
#include <ispentit/split_editor.hpp>
#include <ispentit/statements.hpp>
#include <ispentit/import_review.hpp>
#include <QThread>
#include <QtConcurrent>
#include <QFutureWatcher>
#include <QDate>
#include <ispentit/date_format.hpp>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QSettings>
#include <QCryptographicHash>
#include <QGuiApplication>
#include <QScreen>
#include <QWindow>
#include <QTimer>
#include <QStandardPaths>
#include <QUuid>
#include <QUrl>
#include <chrono>
#include <thread>
#include <map>
#include <set>
using namespace ispentit;
QString ImportModel::statusExplanation(const QString& message) const { return ispentit::statusExplanation(message); }
namespace {
QVariantList sidebarAccounts(const QVariantList& accounts,const QString& key) {
    auto remaining=accounts;QVariantList ordered;
    for(const auto& id:QSettings().value(key).toStringList()) {
        const auto found=std::find_if(remaining.begin(),remaining.end(),[&](const QVariant& value){return value.toMap().value("id").toString()==id;});
        if(found!=remaining.end()){ordered.push_back(*found);remaining.erase(found);}
    }
    ordered.append(remaining);return ordered;
}
QString text(std::string_view s) { return QString::fromUtf8(s.data(),static_cast<qsizetype>(s.size())); }
QString occurrenceKey(const imports::Occurrence& id) { return text(id.batch)+":"+QString::number(id.ordinal); }
// Suggestion and result marks for the ledger. A payment shown twice is the bank
// line plus the extra entry created from the other account. A result mark is a
// merge that kept this row, or a link between two postings that both stay.
void publishLedgerAttention(app::ImportRepository& repo,const app::ReviewSheet& review,QVariantMap& state) {
    QVariantMap merged,linked,doubles;
    const auto pendingLinks=repo.pending_review_links();
    for(const auto& id:repo.merge_survivors())merged.insert(occurrenceKey(id),true);
    if(repo.transfers_supported()){
        std::map<std::int64_t,QString> names;
        for(const auto& account:repo.accounts())names.emplace(account.identity,text(account.name));
        for(const auto& account:repo.archived_accounts())names.emplace(account.identity,text(account.name));
        const auto accountName=[&](std::int64_t id){const auto found=names.find(id);return found==names.end()?QString("the other account"):found->second;};
        const auto kept=[](const transfers::Side& side){return side.independent_evidence || side.ledger_entry;};
        // Same shape Review uses for a generated counterpart that a bank line can replace.
        const auto disposable=[](const transfers::Side& side){return !side.independent_evidence && !side.ledger_entry && !side.attached_evidence && !side.proposed_evidence && !side.accepted_unmatched;};
        struct Created {imports::Occurrence entry;std::int64_t account=0;QString payee;};
        std::map<QString,Created> generated;
        QMap<QString,QStringList> linkNames;
        for(const auto& value:repo.transfers()){
            const auto& link=value.link;
            if(link.unresolved || link.destination_released || link.origin.state==transfers::State::removed || link.destination.state==transfers::State::removed)continue;
            if(kept(link.origin) && disposable(link.destination))generated.emplace(occurrenceKey(link.origin.endpoint.entry),Created{link.destination.endpoint.entry,link.destination.endpoint.account,text(value.payee)});
            if(!kept(link.origin) || !kept(link.destination))continue;
            const auto mark=[&](const transfers::Side& side,std::int64_t other){
                if(repo.transaction_accepted(side.endpoint.entry) && std::find(pendingLinks.begin(),pendingLinks.end(),link.identity)==pendingLinks.end())return;
                const auto key=occurrenceKey(side.endpoint.entry);const auto name=accountName(other);
                if(!linkNames[key].contains(name))linkNames[key].push_back(name);
            };
            mark(link.origin,link.destination.endpoint.account);mark(link.destination,link.origin.endpoint.account);
        }
        for(auto it=linkNames.cbegin();it!=linkNames.cend();++it)linked.insert(it.key(),QString("Linked to ")+it.value().join(" and "));
        const auto add=[&](const imports::Occurrence& self,const QString& payee,const QVariantMap& peer){
            const auto key=occurrenceKey(self);auto row=doubles.value(key).toMap();
            row.insert("key",key);row.insert("account",QString::number(peer.value("rowAccount").toLongLong()));row.insert("batch",text(self.batch));row.insert("ordinal",static_cast<int>(self.ordinal));row.insert("payee",payee);
            auto peers=row.value("peers").toList();
            for(const auto& existing:peers)if(existing.toMap().value("key").toString()==peer.value("key").toString())return;
            auto stored=peer;stored.remove("rowAccount");peers.push_back(stored);row.insert("peers",peers);doubles.insert(key,row);
        };
        for(const auto& question:review.questions){
            if(question.kind!=app::ReviewKind::link || question.rows.size()<2)continue;
            const auto& origin=question.rows.front();
            for(std::size_t i=1;i<question.rows.size();++i){
                const auto& candidate=question.rows[i];
                const bool multi=origin.draft.transaction.allocations().size()>1 || candidate.draft.transaction.allocations().size()>1;
                const bool needsSplit=multi && candidate.suggested_left_allocation.empty();
                const auto consider=[&](const app::ReviewTransaction& bank,const Created& created,const app::ReviewTransaction& other){
                    if(created.account!=bank.account || created.entry==bank.identity || repo.transaction_accepted(bank.identity))return;
                    QVariantMap shared{{"question",text(question.key)},{"originBatch",text(origin.identity.batch)},{"originOrdinal",static_cast<int>(origin.identity.ordinal)},{"counterpartBatch",text(candidate.identity.batch)},{"counterpartOrdinal",static_cast<int>(candidate.identity.ordinal)},{"leftAllocation",text(candidate.suggested_left_allocation)},{"rightAllocation",text(candidate.suggested_right_allocation)},{"needsSplit",needsSplit},{"bankPayee",text(bank.draft.payee)},{"createdPayee",created.payee.isEmpty()?QString("Extra entry"):created.payee},{"otherAccount",accountName(other.account)},{"rowAccount",QString::number(bank.account)}};
                    auto createdPeer=shared;createdPeer.insert("key",occurrenceKey(created.entry));createdPeer.insert("batch",text(created.entry.batch));createdPeer.insert("ordinal",static_cast<int>(created.entry.ordinal));createdPeer.insert("payee",created.payee.isEmpty()?QString("Extra entry"):created.payee);
                    auto bankPeer=shared;bankPeer.insert("key",occurrenceKey(bank.identity));bankPeer.insert("batch",text(bank.identity.batch));bankPeer.insert("ordinal",static_cast<int>(bank.identity.ordinal));bankPeer.insert("payee",text(bank.draft.payee));
                    add(bank.identity,text(bank.draft.payee),createdPeer);add(created.entry,created.payee.isEmpty()?QString("Extra entry"):created.payee,bankPeer);
                };
                const auto fromOrigin=generated.find(occurrenceKey(origin.identity));
                if(fromOrigin!=generated.end())consider(candidate,fromOrigin->second,origin);
                const auto fromCandidate=generated.find(occurrenceKey(candidate.identity));
                if(fromCandidate!=generated.end())consider(origin,fromCandidate->second,candidate);
            }
        }
    }
    state["mergedRows"]=merged;state["linkedRows"]=linked;state["transferDoubles"]=doubles;
}
std::string str(const QVariant& v) { return v.toString().toUtf8().toStdString(); }
QString money(const Money& m, const AmountFormat& amountFormat) { return text(display_amount(m,amountFormat)); }
// Restores the worker's selected account after a cross-account fact read.
struct AccountRestore {
    app::ImportRepository& repo;
    std::int64_t home;
    bool moved=false;
    explicit AccountRestore(app::ImportRepository& repository):repo(repository),home(repository.account().identity){}
    void select(std::int64_t id){if(id!=repo.account().identity){repo.select_account(id);moved=true;}}
    void restore(){if(!moved)return;repo.select_account(home);moved=false;}
    ~AccountRestore(){if(!moved)return;try{repo.select_account(home);}catch(...){}}
};
struct TransferChoice {
    transfers::AllocationFact fact;
    std::int64_t revision=0;
    std::string payee,memo,link;
    bool linked=false;
};
TransferChoice read_transfer_choice(app::ImportRepository& repo,const QVariantMap& endpoint,bool ordinaryCategory=false){
    const auto account=endpoint.value("account").toString().toLongLong();
    const auto batch=str(endpoint.value("batch"));
    const auto ordinal=static_cast<std::size_t>(endpoint.value("ordinal").toUInt());
    auto allocation=str(endpoint.value("allocation"));
    if(account<=0 || batch.empty()) throw std::invalid_argument("Choose a transaction");
    AccountRestore guard(repo);
    guard.select(account);
    const auto links=repo.transfers();
    const imports::Occurrence id{batch,ordinal};
    const auto batches=repo.batches();
    const auto info=std::find_if(batches.begin(),batches.end(),[&](const auto& item){return item.id==batch;});
    std::optional<imports::DraftRow> row;
    std::int64_t revision=0;
    bool committed=false;
    if(info!=batches.end()){
        revision=info->revision;
        committed=repo.transaction_accepted(id);
        const bool editable=info->state==app::BatchState::pending || info->state==app::BatchState::protected_drafts;
        if(!committed && !editable) throw std::invalid_argument(ordinaryCategory?"Resolve this transaction in Review before changing its category.":"Resolve the draft before assigning a transfer");
        if(committed){
            const auto entry=repo.committed_entry(id);
            if(!entry.current.active) throw std::invalid_argument("This transfer changed. Select it again before continuing.");
            row=entry.current.draft;
        }else{
            const auto loaded=repo.row(id);
            if(loaded.excluded_by_clear || !loaded.draft || (loaded.decision.disposition!=imports::Disposition::include && !(ordinaryCategory && loaded.decision.disposition==imports::Disposition::unresolved)))
                throw std::invalid_argument(ordinaryCategory?"Resolve this transaction in Review before changing its category.":"Resolve the draft before assigning a transfer");
            row=*loaded.draft;
        }
        if(allocation.empty()){
            if(row->transaction.allocations().size()!=1)
                throw std::invalid_argument("Choose which split to transfer.");
            allocation=row->transaction.allocations().front().identity;
        }
    }
    const transfers::Side* matched=nullptr;
    const app::TransferView* host=nullptr;
    for(const auto& value:links)for(const auto* side:{&value.link.origin,&value.link.destination}){
        if(row && (value.link.unresolved || value.link.destination_released))continue;
        if(side->state==transfers::State::removed || side->endpoint.account!=account || side->endpoint.entry!=id) continue;
        if(!allocation.empty() && side->endpoint.allocation!=allocation) continue;
        if(matched) throw std::invalid_argument("Choose which split to transfer.");
        matched=side;host=&value;
    }
    if(!row && !matched) throw std::invalid_argument("Transfer entry is unavailable");
    if(row){
        const auto& allocations=row->transaction.allocations();
        const auto found=std::find_if(allocations.begin(),allocations.end(),[&](const auto& value){return value.identity==allocation;});
        if(found==allocations.end()) throw std::invalid_argument("Choose a transfer split");
        if(matched && (matched->amount!=found->amount || matched->date!=row->date))
            throw std::invalid_argument("This transfer changed. Select it again before continuing.");
    }
    const bool linked=host && !host->link.unresolved;
    TransferChoice choice{transfers::AllocationFact{{account,id,allocation},Money(0,repo.account().currency),"",transfers::State::draft,false,false,false},0,{},{},{},false};
    if(matched){
        const bool generated=!matched->independent_evidence && !matched->manually_entered && !matched->attached_evidence;
        choice={transfers::AllocationFact{matched->endpoint,matched->amount,matched->date,matched->state,matched->independent_evidence,generated,matched->manually_entered,matched->ledger_entry},(matched->independent_evidence || matched->ledger_entry)?revision:0,host->payee,host->memo,linked?host->link.identity:std::string{},linked};
    }else{
        const auto& allocations=row->transaction.allocations();
        const auto found=std::find_if(allocations.begin(),allocations.end(),[&](const auto& value){return value.identity==allocation;});
        const bool imported=!info->manual;
        choice={transfers::AllocationFact{{account,id,found->identity},found->amount,row->date,committed?transfers::State::committed:transfers::State::draft,imported,false,!imported,!imported},revision,row->payee,row->memo,{},false};
    }
    guard.restore();
    return choice;
}
QString evidencePreview(std::string_view bytes) {
    constexpr std::size_t limit=64*1024;
    const auto part=bytes.substr(0,limit);
    const auto prefix=bytes.size()>limit ? QString("Preview: first 65536 of %1 bytes.\n").arg(bytes.size()) : QString{};
    if(!qif::valid_utf8(part) || part.find('\0')!=part.npos)
        return prefix+"This part of the file is not readable text. Original bytes:\n"+QString::fromLatin1(QByteArray(part.data(),static_cast<qsizetype>(part.size())).toHex(' '));
    return prefix+text(part);
}
std::string identity() { return QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString(); }
QString markText(const std::optional<RuleMark>& mark){return mark?text(mark->identity)+" v"+QString::number(mark->version):QString{};}
QString ownerName(FieldOwnership owner){
    switch(owner){case FieldOwnership::untracked:return "untracked";case FieldOwnership::source:return "source";case FieldOwnership::manual:return "manual";case FieldOwnership::rule:return "rule";}
    return {};
}
QVariantMap allocationMap(const Allocation& a,const QVariantMap& labels, const AmountFormat& amountFormat) {
    const auto categoryId=a.category_binding?text(a.category_binding->identity):QString{};
    const auto display=labels.value(categoryId).toMap();
    auto label=qif::transfer_destination(a.category)?"Transfer destination: "+text(a.category):categoryId.isEmpty()?(a.category.empty()?QString("Uncategorized"):"Unmapped: "+text(a.category)):display.value("path",text(a.category)).toString()+(display.value("archived").toBool()?" [Archived]":"");
    const auto destination=qif::transfer_destination(a.category).value_or(a.category);
    QString accountId;
    for(const auto& value:labels.value("@aliases").toList()) {
        const auto alias=value.toMap();if(!app::account_name_matches(str(alias.value("name")),destination))continue;
        if(!accountId.isEmpty() && accountId!=alias.value("accountId").toString()){label="Ambiguous account alias: "+text(a.category);break;}
        accountId=alias.value("accountId").toString();label=categoryId.isEmpty()?"Transfer destination: "+alias.value("display").toString():"Category/account name conflict: "+display.value("path",text(a.category)).toString();
    }
    return {{"category",text(a.category)},{"memo",text(a.memo)},{"amount",money(a.amount,amountFormat)},
        {"transferDestination",qif::transfer_destination(a.category)?text(std::string(*qif::transfer_destination(a.category))):QString{}},{"transferLabel",money(a.amount,amountFormat)+" · "+label+" · "+text(a.identity)},{"categoryId",categoryId},{"bindingRevision",a.category_binding?QString::number(a.category_binding->catalog_revision):QString{}},
        {"allocationId",text(a.identity)},{"categoryDisplay",label},{"reviewLabel",money(a.amount,amountFormat)+" · "+label},{"categoryTouched",false},{"memoTouched",false},
        {"transferAmount",!accountId.isEmpty() || qif::transfer_destination(a.category).has_value()},{"sourceOrdinal",a.source_ordinal?QVariant(static_cast<int>(*a.source_ordinal)):QVariant(-1)},
        {"categoryOwner",ownerName(a.category_owner)},{"memoOwner",ownerName(a.memo_owner)},{"categoryRule",markText(a.category_rule)},{"memoRule",markText(a.memo_rule)}};
}
QVariantList allocations(const Transaction& t,const QVariantMap& labels, const AmountFormat& amountFormat) {
    QVariantList out;for(const auto& a:t.allocations())out.push_back(allocationMap(a,labels,amountFormat));return out;
}
QVariantMap draft(const imports::DraftRow& d,const QVariantMap& labels,std::string_view format, const AmountFormat& amountFormat) {
    return {{"date",text(display_date(d.date,format))},{"payee",text(d.payee)},{"memo",text(d.memo)},
        {"payeeOwner",ownerName(d.payee_owner)},{"memoOwner",ownerName(d.memo_owner)},{"payeeRule",markText(d.payee_rule)},{"memoRule",markText(d.memo_rule)},
        {"remainderAllocation",text(d.remainder_allocation)},{"manualSplitAmounts",d.manual_split_amounts},{"currencyDefinition",text(d.transaction.effective_total().currency().definition_id())},
        {"total",money(d.transaction.effective_total(),amountFormat)},{"splits",allocations(d.transaction,labels,amountFormat)}};
}
QString scopeName(rules::Scope scope){return scope==rules::Scope::split?"split":"transaction";}
QString inputName(rules::InputField input){return input==rules::InputField::memo?"memo":input==rules::InputField::category?"category":"payee";}
QVariantMap ruleMap(const app::RuleDefinitionImage& rule){
    return {{"id",text(rule.identity)},{"label",text(rule.label)},{"enabled",rule.enabled},{"scope",scopeName(rule.scope)},{"input",inputName(rule.input)},
        {"expression",text(rule.expression)},{"payeeTemplate",rule.actions.payee_template?text(*rule.actions.payee_template):QString{}},
        {"memoTemplate",rule.actions.memo_template?text(*rule.actions.memo_template):QString{}},{"categoryId",rule.actions.category?text(*rule.actions.category):QString{}},
        {"inheritParent",rule.actions.inherit_parent}};
}
std::optional<std::string> actionText(const QVariant& value){const auto body=str(value);if(body.empty())return {};return body;}
app::RuleDefinitionImage imageFrom(const QVariantMap& value){
    app::RuleDefinitionImage rule;rule.identity=str(value.value("id"));rule.label=str(value.value("label"));rule.enabled=value.value("enabled").toBool();
    const auto scope=value.value("scope").toString();const auto input=value.value("input").toString();
    if(scope!="transaction" && scope!="split")throw std::invalid_argument("Unknown rule scope");
    if(input!="payee" && input!="memo" && input!="category")throw std::invalid_argument("Unknown rule input");
    rule.scope=scope=="split"?rules::Scope::split:rules::Scope::transaction;
    rule.input=input=="memo"?rules::InputField::memo:input=="category"?rules::InputField::category:rules::InputField::payee;
    rule.expression=str(value.value("expression"));
    rule.actions.memo_template=actionText(value.value("memoTemplate"));
    rule.actions.inherit_parent=rule.scope==rules::Scope::split && value.value("inheritParent").toBool();
    if(rule.scope==rules::Scope::transaction)rule.actions.payee_template=actionText(value.value("payeeTemplate"));
    if(!rule.actions.inherit_parent)rule.actions.category=actionText(value.value("categoryId"));
    return rule;
}
QString effectName(rules::Effect effect){
    switch(effect){case rules::Effect::applied:return "applied";case rules::Effect::compatible:return "compatible";case rules::Effect::competing:return "competing";
        case rules::Effect::transfer_protected:return "transfer_protected";case rules::Effect::manual_protected:return "manual_protected";case rules::Effect::missing_parent:return "missing_parent";}
    return {};
}
QString effectWording(rules::Effect effect){
    switch(effect){case rules::Effect::applied:return "This rule sets the value.";
        case rules::Effect::compatible:return "Also matches; an earlier rule already sets the same value.";
        case rules::Effect::competing:return "Also matches; an earlier rule sets a different value.";
        case rules::Effect::transfer_protected:return "Transfer destination is preserved; resolve it in Transfers";
        case rules::Effect::manual_protected:return "Matches, but keeps the value you entered.";
        case rules::Effect::missing_parent:return "The transaction has no category to use.";}
    return {};
}
QString diffWording(bool removed,bool assigned){
    QStringList parts;
    if(removed)parts<<"Derived value will be cleared and the source value restored, or the previous rule mark replaced";
    if(assigned)parts<<"New rule assignment";
    return parts.join(" ");
}
QString fieldName(app::RuleField field){
    switch(field){case app::RuleField::payee:return "payee";case app::RuleField::memo:return "memo";
        case app::RuleField::allocation_memo:return "split memo";case app::RuleField::allocation_category:return "split category";}
    return {};
}

QString ruleSaveRefreshFailure(const QString&){return "Rules were saved, but the screen could not update. Reopen the file and check Rules before making more changes.";}
QString ruleApplyRefreshFailure(const QString&){return "Rule changes were saved, but the screen could not update. Reopen the file and check the transactions before making more changes.";}
QString ruleReapplyRefreshFailure(const QString&){return "Rule changes were saved, but the screen could not update. Reopen the file and check the transactions before making more changes.";}
QString phaseFor(const QString& action){
    if(action=="open"||action=="unlock")return "Opening file";
    if(action=="close")return "Closing file…";
    if(action=="import")return "Reading statement file";
    if(action=="resume")return "Importing transactions";
    if(action=="commit")return "Accepting transactions";
    if(action=="change_password")return "Changing password";
    if(action=="date_format")return "Saving date format";
    if(action=="exchange_import")return "Importing definitions";
    if(action.startsWith("report_pdf_"))return "Preparing PDF…";
    if(action=="exchange_qif_export")return "Exporting QIF…";
    if(action=="exchange_export")return "Exporting iSpentIt definitions…";
    if(action.startsWith("exchange_"))return "Preparing file exchange…";
    if(action=="review_answer")return "Saving Review decision";
    if(action=="review_rejected_merge_preview")return "Checking the selected payment";
    if(action=="review_batch")return "Checking selected matches";
    if(action=="assign_transfer_batch")return "Assigning selected transfers";
    if(action=="release_transfer_batch")return "Changing categories";
    if(action=="undo_transfer_assignment")return "Undoing transfer assignment";
    if(action=="review_undo")return "Undoing Review decision";
    if(action=="unmerge")return "Unmerging";
    if(action=="create")return "Creating file";
    if(action=="save" || action=="accept_edit")return "Accepting edit";
    if(action=="redo_action")return "Redoing action";
    if(action=="undo_action")return "Undoing action";
    if(action=="undo_edit")return "Undoing edit";
    if(action=="preview_deletion")return "Checking transactions to delete";
    if(action=="delete_selection")return "Deleting selected transactions";
    if(action=="rename_payee_selection")return "Renaming selected payees";
    if(action=="set_memo_selection")return "Setting selected memos";
    if(action=="restore_imported_selection")return "Restoring imported values";
    if(action=="preview_change")return "Preparing change preview";
    if(action=="apply_change")return "Saving changes";
    if(action=="report_show")return "Calculating report";
    if(action=="report_save")return "Saving reports";
    if(action=="rules_load"||action=="rules_discard"||action=="rules_prefill")return "Loading rules";
    if(action=="rules_preview")return "Evaluating rules";
    if(action=="rules_save")return "Saving rules";
    if(action=="rules_apply" || action=="rules_account_apply")return "Applying rules";
    if(action=="rules_account_undo")return "Undoing rule application";
    if(action=="rules_reapply_preview")return "Checking rules against accepted transactions";
    if(action=="rules_reapply_apply")return "Reapplying rules";
    if(action=="rename_account")return "Renaming account";
    if(action=="archive_account")return "Archiving account";
    if(action=="reactivate_account")return "Reactivating account";
    if(action=="delete_account")return "Deleting empty account";
    if(action=="correct_opening")return "Correcting opening balance";
    if(action=="reassign_currency")return "Reassigning account currency";
    if(action=="undo_account")return "Undoing account change";
    return "Updating view";
}
QString changeName(app::ChangeKind kind) {
    switch(kind) {case app::ChangeKind::publication:return "Transactions accepted";case app::ChangeKind::correct:return "Correction";
        case app::ChangeKind::remove:return "Removal";case app::ChangeKind::undo:return "Undo";case app::ChangeKind::transfer:return "Transfer";}
    return {};
}
QString snapshotText(const app::EntrySnapshot& entry,std::string_view format, const AmountFormat& amountFormat) {
    const auto& d=entry.draft;
    return QString("%1\n%2 · %3\nMemo: %4\nAmount: %5 %6 · imported amount: %7")
        .arg(entry.active?"Active":"Removed",text(display_date(d.date,format)),text(d.payee),text(d.memo),
        text(d.transaction.effective_total().currency().code()),money(d.transaction.effective_total(),amountFormat),d.transaction.original_imported_amount()?money(*d.transaction.original_imported_amount(),amountFormat):QString("Unavailable"));
}
QVariantMap snapshotMap(const app::EntrySnapshot& entry,const QString& label,std::string_view format, const AmountFormat& amountFormat) {
    return {{"label",label},{"summary",snapshotText(entry,format,amountFormat)},{"splits",allocations(entry.draft.transaction,{},amountFormat)}};
}
QString balanceImpact(const Money& before,const Money& change,const Money& after, const AmountFormat& amountFormat) {
    return text(before.currency().code())+" account balance: "+money(before,amountFormat)+" · change "+money(change,amountFormat)+" · resulting balance "+money(after,amountFormat);
}
imports::DraftRow editedDraft(const QVariantMap& a,const std::optional<Money>& original,app::ImportRepository& repo,
                             const imports::DraftRow* baseline,const qif::Record* source, const AmountFormat& amountFormat) {
    std::vector<Allocation> values;const auto splits=a.value("splits").toList();
    if(splits.size()>static_cast<qsizetype>(qif::max_allocations)) throw std::invalid_argument("Too many splits");
    const auto* prior=baseline?&baseline->transaction.allocations():source?&source->source_allocations:nullptr;
    for(const auto& value:splits) {
        const auto v=value.toMap();const auto allocationId=str(v.value("allocationId"));const Allocation* old=nullptr;
        if(prior && !allocationId.empty())for(const auto& candidate:*prior)if(candidate.identity==allocationId){old=&candidate;break;}
        Allocation next{str(v.value("category")),str(v.value("memo")),evaluate_amount(str(v.value("amount")),repo.account().currency,amountFormat)};
        // Marks come from the stored baseline. A touched field becomes manual and drops its mark.
        if(old) {next.identity=old->identity;next.source_ordinal=old->source_ordinal;next.category_binding=old->category_binding;next.category_owner=old->category_owner;next.memo_owner=old->memo_owner;next.category_rule=old->category_rule;next.memo_rule=old->memo_rule;}
        else if(repo.categories_supported()){
            next.identity=allocationId.empty()?identity():allocationId;next.category_owner=FieldOwnership::manual;next.memo_owner=FieldOwnership::manual;
            if(!baseline && source)for(std::size_t i=0;i<source->source_allocation_fields.size();++i)if(allocationId=="source-"+std::to_string(i)){
                next.source_ordinal=i;
                if(next.category==source->source_allocation_fields[i].category)next.category_owner=FieldOwnership::source;
                if(next.memo==source->source_allocation_fields[i].memo)next.memo_owner=FieldOwnership::source;
            }
        }
        const auto chosen=str(v.value("categoryId"));const auto oldId=old && old->category_binding?old->category_binding->identity:std::string{};
        const bool retainedSourceCategory=!old && source && next.source_ordinal && *next.source_ordinal<source->source_allocation_fields.size()
            && chosen.empty() && next.category==source->source_allocation_fields[*next.source_ordinal].category;
        const bool categoryChanged=v.value("categoryTouched").toBool() || (!old && !retainedSourceCategory) || chosen!=oldId || (old && next.category!=old->category);
        if(repo.categories_supported() && categoryChanged) {
            if(!chosen.empty()) {
                const auto display=repo.resolve_category(chosen);if(!display.assignable)throw std::invalid_argument("Choose an available category");
                const auto catalog=repo.category_catalog();
                if(v.value("bindingRevision").toString().toLongLong()!=catalog.revision)throw std::invalid_argument("Categories changed. Choose the category again.");
                next.category_binding=CategoryBinding{chosen,catalog.revision};next.category=display.path;
            } else next.category_binding.reset();
            next.category_owner=FieldOwnership::manual;next.category_rule.reset();
        }
        if(v.value("memoTouched").toBool() || (old && next.memo!=old->memo)){next.memo_owner=FieldOwnership::manual;next.memo_rule.reset();}
        if(a.value("restoreImportedText").toBool() && !v.value("memoTouched").toBool() && source && next.source_ordinal
            && *next.source_ordinal<source->source_allocation_fields.size() && next.memo==source->source_allocation_fields[*next.source_ordinal].memo){
            next.memo_owner=FieldOwnership::source;next.memo_rule.reset();
        }
        values.push_back(std::move(next));
    }
    const auto total=evaluate_amount(str(a.value("total")),repo.account().currency,amountFormat);
    const bool reassigned=(original && original->currency()!=total.currency()) || (source && source->source_currency && *source->source_currency!=total.currency());
    imports::DraftRow result{str(a.value("date")),str(a.value("payee")),str(a.value("memo")),
        Transaction::repaired_import(original,total,std::move(values),reassigned)};
    const auto oldPayee=baseline?baseline->payee:source?source->payee:std::string{};
    const auto oldMemo=baseline?baseline->memo:source?source->memo:std::string{};
    result.remainder_allocation=baseline && !baseline->remainder_allocation.empty()?baseline->remainder_allocation:str(a.value("remainderAllocation"));
    result.manual_split_amounts=(baseline && baseline->manual_split_amounts) || a.value("manualSplitAmounts").toBool();
    result.payee_owner=baseline?baseline->payee_owner:source?FieldOwnership::source:FieldOwnership::manual;
    result.memo_owner=baseline?baseline->memo_owner:source?FieldOwnership::source:FieldOwnership::manual;
    result.payee_rule=baseline?baseline->payee_rule:std::nullopt;
    result.memo_rule=baseline?baseline->memo_rule:std::nullopt;
    if(a.value("payeeTouched").toBool() || result.payee!=oldPayee){result.payee_owner=FieldOwnership::manual;result.payee_rule.reset();}
    if(a.value("memoTouched").toBool() || result.memo!=oldMemo){result.memo_owner=FieldOwnership::manual;result.memo_rule.reset();}
    if(a.value("restoreImportedText").toBool() && source){
        if(!a.value("payeeTouched").toBool() && result.payee==source->payee){result.payee_owner=FieldOwnership::source;result.payee_rule.reset();}
        if(!a.value("memoTouched").toBool() && result.memo==source->memo){result.memo_owner=FieldOwnership::source;result.memo_rule.reset();}
    }
    return result;
}

std::map<std::size_t,std::int64_t> transferDestinations(const QVariantMap& edit) {
    std::map<std::size_t,std::int64_t> destinations;
    const auto splits=edit.value("splits").toList();
    for(qsizetype i=0;i<splits.size();++i) {
        const auto account=splits[i].toMap().value("transferAccount").toString();
        if(account.isEmpty())continue;
        bool parsed=false;
        const auto destination=account.toLongLong(&parsed);
        if(!parsed || destination<0)throw std::invalid_argument("Choose a transfer account.");
        destinations.emplace(static_cast<std::size_t>(i),destination);
    }
    return destinations;
}

// Presentation labels only. The stored category stays unchanged.
template<class Repository>
std::map<std::tuple<std::int64_t,imports::Occurrence,std::string>,std::string> transferCategoryLabels(const Repository& repo) {
    std::map<std::tuple<std::int64_t,imports::Occurrence,std::string>,std::string> labels;
    if(!repo.transfers_supported()) return labels;
    std::map<std::int64_t,std::string> names;
    for(const auto& account:repo.accounts()) names[account.identity]=account.name;
    for(const auto& account:repo.archived_accounts()) names[account.identity]=account.name;
    const auto key=[](const transfers::Endpoint& endpoint){return std::make_tuple(endpoint.account,endpoint.entry,endpoint.allocation);};
    for(const auto& value:repo.transfers()) if(!value.link.unresolved && !value.link.destination_released && value.link.origin.state!=transfers::State::removed && value.link.destination.state!=transfers::State::removed) {
        labels[key(value.link.origin.endpoint)]=names.at(value.link.destination.endpoint.account)+" [Account]";
        labels[key(value.link.destination.endpoint)]=names.at(value.link.origin.endpoint.account)+" [Account]";
    }
    return labels;
}

}
namespace diag = ispentit::diagnostics;
struct ImportModel::Worker {
    bool diagnosticSaved=false,diagnosticUnchanged=false,diagnosticPresentationFailed=false;
    struct PresentationRead {
        bool& failed;int exceptions=std::uncaught_exceptions();
        ~PresentationRead(){if(std::uncaught_exceptions()>exceptions)failed=true;}
    };
    void observedSaved(diag::Code stage=diag::Code::unclassified) noexcept {
        diagnosticSaved=true;diag::durable(stage);
    }
    std::string dateFormat="YYYY-MM-DD";
    AmountFormat amountFormat;
    QString dateText(std::string_view iso) const {return text(display_date(iso,dateFormat));}
    std::unique_ptr<app::DocumentGateway> gateway;
    bool active=false,projected=true;
    QString path,filter,passwordNotice;
    bool canOpen=false, welcomePassword=false, overwriteRequired=false;
    int sort=0; bool descending=true;
    QVariantMap selected,receipt,changePreview,changeReceipt,transferReceipt,transferMergePreview;
    QString reviewSource;
    QVariantMap reviewLinkPreview, linkExclusionPreview;
    QVariantMap exchangePreview;
    QJsonObject exchangeDocument;
    app::ActionToken exchangeToken;
    QVariantList qifExportAccounts;
    QString exchangeMessage;

    std::optional<app::UndoPreview> cachedUndo;
    QString cachedUndoLabel,cachedUndoChange;
    std::optional<app::LinkExclusion> preparedLinkExclusion;
    std::int64_t linkExclusionGeneration=0;
    std::optional<app::TransferRequest> preparedMerge;
    std::string mergeOperation;
    QVariantList transferCandidates;QString candidateLink;
    QVariantMap bulkPreview,bulkReceipt,deletionPreview;
    struct PreparedImport {std::string id,bytes,label;statements::Index document;qif::DateOrder profile;};
    std::optional<PreparedImport> preparedImport, dateImport;
    QVariantMap importUndoPreview;
    QVariantMap importDateQuestion;
    QVariantList importPlan,importMappingArgs;
    QString importTarget,cleanupNoticePath,importFeedback,reviewFeedback;bool importDestination=false,startupCleanupNotice=false;
    std::optional<std::vector<app::ImportAccountMapping>> preparedMappings;

    std::optional<app::BulkPreview> preparedBulk;
    std::string bulkOperation;
    std::set<imports::Occurrence> selection;
    std::optional<imports::Occurrence> selectionAnchor;
    std::optional<imports::Occurrence> selectionFocus;
    struct AccountView {QString filter;bool projected;int sort;bool descending;std::string batch;std::size_t ordinal;std::set<imports::Occurrence> selection;std::optional<imports::Occurrence> anchor,focus;};
    std::map<std::int64_t,AccountView> accountViews;
    QString sortDocument;
    QString bankMatchSettingsKey;
    std::set<std::int64_t> bankMatchOptionalAccounts;
    std::optional<std::int64_t> sortAccount;
    QString sortSettingsGroup() const {
        const QFileInfo file(path);
        const auto canonical=file.canonicalFilePath();
        const auto location=canonical.isEmpty()?file.absoluteFilePath():canonical;
        return "LedgerSort/"+QString::fromLatin1(QCryptographicHash::hash(location.toUtf8(),QCryptographicHash::Sha256).toHex());
    }
    // A file path with no saved choice merges and links one-to-one suggestions.
    // A saved false stays off. Callers pass the leaf AutoMerge or AutoLink.
    bool automaticReviewPreference(const QString& leaf) const {
        return QSettings().value(sortDocument+"/"+leaf,true).toBool();
    }
    QString bankMatchAccountSetting(std::int64_t id) const {
        const auto creation=gateway->repository().account_creation_outcome(id);
        if(!creation)return {};
        // An older backup can precede an account's creation. Guard against
        // applying its old preference if the same number is assigned again.
        QByteArray created;
        for(const auto& field:{creation->name,creation->currency.definition_id(),creation->date}){
            created.append(field.data(),static_cast<qsizetype>(field.size()));
            created.append('\0');
        }
        return QString::number(id)+":"+QString::fromLatin1(QCryptographicHash::hash(created,QCryptographicHash::Sha256).toHex());
    }
    void loadBankMatchSettings() {
        bankMatchOptionalAccounts.clear();bankMatchSettingsKey.clear();
        const auto file=gateway->repository().local_preferences_identity();
        if(file.empty())return;
        bankMatchSettingsKey=sortDocument+"/BankMatchOptional/"+QString::fromLatin1(QByteArray(file.data(),static_cast<qsizetype>(file.size())).toHex());
        for(const auto& value:QSettings().value(bankMatchSettingsKey).toStringList()){
            bool valid=false;const auto id=value.section(':',0,0).toLongLong(&valid);
            if(valid && id>0 && value==bankMatchAccountSetting(id))bankMatchOptionalAccounts.insert(id);
        }
    }
    void restoreAccountSort() {
        if(reportLedgerActive)return;
        auto& repo=gateway->repository();
        if(!repo.account_selected()){sortAccount.reset();return;}
        const auto account=repo.account().identity;
        if(sortAccount==account)return;
        sort=0;descending=true;
        if(const auto view=accountViews.find(account);view!=accountViews.end()) {
            sort=view->second.sort;descending=view->second.descending;
        } else {
            const auto saved=QSettings().value(sortDocument+"/"+QString::number(account)).toList();
            bool valid=false;const auto column=saved.size()==2?saved[0].toInt(&valid):0;
            if(valid && column>=0 && column<6 && saved[1].metaType().id()==QMetaType::Bool){sort=column;descending=saved[1].toBool();}
        }
        sortAccount=account;cachedView.reset();
    }
    void saveAccountSort() {
        QSettings settings;
        const auto key=sortDocument+"/"+QString::number(gateway->repository().account().identity);
        const QVariantList value{sort,descending};
        if(settings.value(key).toList()==value)return;
        settings.setValue(key,value);settings.sync();
        if(settings.status()!=QSettings::NoError)throw std::runtime_error("The account sort order could not be saved. Check that Settings is writable and try again.");
    }

    reports::Catalog reportCatalog;
    bool reportsLoaded=false;
    std::optional<reports::Snapshot> reportSnapshot;
    QVariantMap reportResult,reportDetails;
    std::optional<ispentit::ui::pdf::Document> reportPdf;
    QVariantMap reportPdfState;
    QVariantList reportDefinitions;
    bool reportLedgerActive=false;
    std::map<imports::Occurrence,std::int64_t> reportMembers;
    QVariantMap reportRowInfo;
    std::string reportCategory,reportCurrency;
    bool reportTotal=false;
    int reportPeriod=0;
    QString reportPriorFilter;
    int reportPriorSort=0;bool reportPriorDescending=false;
    std::int64_t reportPriorAccount=0;
    static QString reportKey(const imports::Occurrence& id){return text(id.batch)+":"+QString::number(id.ordinal);}
    void reportSelectAccount(const imports::Occurrence& id) {
        const auto found=reportMembers.find(id);
        if(found==reportMembers.end())throw std::invalid_argument("This transaction is not in the opened report.");
        auto& repo=gateway->repository();
        if(repo.account().identity!=found->second){repo.select_account(found->second);metadata.clear();cachedAccount.reset();cachedLedger.reset();}
    }
    void reportRequireMembers(const std::set<imports::Occurrence>& ids) {
        for(const auto& id:ids)if(reportMembers.find(id)==reportMembers.end())throw std::invalid_argument("This transaction is not in the opened report.");
    }
    void reportSelectionAccount(const std::set<imports::Occurrence>& ids) {
        reportRequireMembers(ids);
        std::optional<std::int64_t> account;
        for(const auto& id:ids){const auto found=reportMembers.find(id);
            if(account && *account!=found->second)throw std::invalid_argument("Select transactions from one account for a group edit.");
            account=found->second;
        }
        if(!ids.empty())reportSelectAccount(*ids.begin());
    }

    reports::Definition readReport(const QVariantMap& value) const {
        reports::Definition d;d.id=str(value.value("id"));d.name=str(value.value("name"));d.graph=str(value.value("graph","bar"));
        for(const auto& id:value.value("accounts").toList()){bool ok=false;const auto n=id.toString().toLongLong(&ok);if(!ok)throw std::invalid_argument("Invalid account selection.");d.accounts.push_back(n);}
        for(const auto& id:value.value("categories").toList())d.categories.push_back(str(id));
        for(const auto& item:value.value("periods").toList()){const auto p=item.toMap();d.periods.push_back({str(p.value("preset")),str(p.value("start")),str(p.value("end"))});}
        std::sort(d.accounts.begin(),d.accounts.end());std::sort(d.categories.begin(),d.categories.end());
        reports::validate(d);return d;
    }
    QVariantMap reportMap(const reports::Definition& d) const {
        QVariantList accounts,categories,periods;
        for(auto id:d.accounts)accounts.push_back(QString::number(id));
        for(const auto& id:d.categories)categories.push_back(text(id));
        for(const auto& p:d.periods)periods.push_back(QVariantMap{{"preset",text(p.preset)},{"start",text(p.start)},{"end",text(p.end)}});
        return {{"id",text(d.id)},{"name",text(d.name)},{"graph",text(d.graph)},{"accounts",accounts},{"categories",categories},{"periods",periods}};
    }
    void loadReports(){
        reportCatalog=gateway->repository().report_catalog();reportDefinitions.clear();
        for(const auto& d:reportCatalog.definitions)reportDefinitions.push_back(reportMap(d));reportsLoaded=true;
    }
    QVariantList reportPeriodKey(const reports::Definition& definition,std::size_t index) const {
        QVariantList key;
        for(auto row=std::optional{index};row;row=reports::period_anchor(definition.periods[*row],*row)){
            const auto& period=definition.periods[*row];
            key.push_back(QVariantMap{{"preset",text(period.preset)},{"start",text(period.start)},{"end",text(period.end)}});
        }
        return key;
    }
    QVariantList reportRanges(const reports::Snapshot& report) const {
        QVariantList ranges;
        for(const auto& p:report.periods)
            ranges.push_back(QVariantMap{{"label",text(p.label)},{"start",dateText(p.start)},{"end",dateText(p.end)}});
        return ranges;
    }
    void showReport(const reports::Definition& d,app::OperationContext& context,const QVariantMap& drill={}){
        auto& repo=gateway->repository();
        auto accounts=repo.accounts();const auto archived=repo.archived_accounts();accounts.insert(accounts.end(),archived.begin(),archived.end());
        std::vector<Currency> currencies;
        for(auto id:d.accounts){const auto found=std::find_if(accounts.begin(),accounts.end(),[&](const auto& a){return a.identity==id;});if(found==accounts.end())throw std::invalid_argument("A selected account is no longer available. Edit the report selection.");currencies.push_back(found->currency);}
        std::vector<reports::Category> labels{{"","Uncategorized"}};
        for(const auto& category:repo.category_catalog().categories)if(!category.deleted)labels.push_back({category.identity,category.name});
        auto calculated=reports::calculate(d,QDate::currentDate().toString(Qt::ISODate).toStdString(),repo.report_entries(d.accounts,context),labels,currencies,[&]{context.checkpoint();});
        int drillPeriod=-1;
        const reports::Result* drillCurrency=nullptr;
        const reports::Category* drillCategory=nullptr;
        const reports::Cell* drillCell=nullptr;
        if(!drill.isEmpty()){
            drillPeriod=drill.value("period",-1).toInt();
            if(drillPeriod<0 || static_cast<std::size_t>(drillPeriod)>=d.periods.size()
               || reportPeriodKey(d,static_cast<std::size_t>(drillPeriod))!=drill.value("periodKey").toList())
                throw std::invalid_argument("This report period changed. Open the report and choose an amount again.");
            const auto currencyId=str(drill.value("currency"));
            const auto currency=std::find_if(calculated.currencies.begin(),calculated.currencies.end(),[&](const auto& c){return c.currency.definition_id()==currencyId;});
            if(currency==calculated.currencies.end())throw std::invalid_argument("This report currency is no longer available. Open the report and choose an amount again.");
            drillCurrency=&*currency;
            if(drill.value("total").toBool())drillCell=&currency->totals.at(static_cast<std::size_t>(drillPeriod));
            else {
                const auto categoryId=str(drill.value("category"));
                const auto category=std::find_if(labels.begin(),labels.end(),[&](const auto& label){return label.id==categoryId;});
                if(category==labels.end() || std::find(d.categories.begin(),d.categories.end(),categoryId)==d.categories.end())
                    throw std::invalid_argument("This report category is no longer available. Open the report and choose an amount again.");
                drillCategory=&*category;
                const auto row=std::find_if(currency->rows.begin(),currency->rows.end(),[&](const auto& r){return r.category.id==categoryId;});
                if(row!=currency->rows.end())drillCell=&row->cells.at(static_cast<std::size_t>(drillPeriod));
            }
        }
        auto ranges=reportRanges(calculated);
        QVariantList results;
        for(const auto& currency:calculated.currencies){
            QVariantList rows,totals;std::int64_t minimum=0,maximum=0;
            for(const auto& row:currency.rows){
                QVariantList cells;
                for(const auto& cell:row.cells){const auto coordinate=static_cast<double>(cell.amount.units());minimum=std::min(minimum,cell.amount.units());maximum=std::max(maximum,cell.amount.units());cells.push_back(QVariantMap{{"amount",money(cell.amount,amountFormat)},{"value",coordinate},{"count",static_cast<int>(cell.entries.size())}});}
                // Colour depends on category identity, not ordering or period.
                const auto hash=QCryptographicHash::hash(text(row.category.id).toUtf8(),QCryptographicHash::Sha256).toHex();
                const auto hue=hash.left(6).toUInt(nullptr,16)%360;
                rows.push_back(QVariantMap{{"id",text(row.category.id)},{"name",text(row.category.name)},{"hue",hue},{"cells",cells}});
            }
            for(const auto& total:currency.totals)totals.push_back(money(total.amount,amountFormat));
            results.push_back(QVariantMap{{"currency",text(currency.currency.code())},{"definition",text(currency.currency.definition_id())},{"rows",rows},{"totals",totals},{"minimum",static_cast<double>(minimum)},{"maximum",static_cast<double>(maximum)},{"minimumLabel",money(Money(minimum,currency.currency),amountFormat)},{"maximumLabel",money(Money(maximum,currency.currency),amountFormat)}});
        }
        QStringList accountNames;for(auto id:d.accounts)for(const auto& account:accounts)if(account.identity==id)accountNames.push_back(text(account.name));
        reportPdf.reset();reportPdfState.clear();
        reportSnapshot=std::move(calculated);if(!reportLedgerActive)reportDetails.clear();
        reportResult={{"id",text(d.id)},{"name",text(d.name)},{"graph",text(d.graph)},{"periods",ranges},{"currencies",results},{"stale",false},{"accountNames",accountNames}};
        if(drillCurrency)openReportDrill(*drillCurrency,drillPeriod,drillCategory,drillCell);
    }
    void reportDrill(const QVariantMap& args){
        if(!reportSnapshot || reportResult.value("stale").toBool())throw std::invalid_argument("Refresh this report before opening its transactions.");
        const int currency=args.value("currency",-1).toInt(),period=args.value("period",-1).toInt(),row=args.value("row",-1).toInt();
        if(currency<0 || static_cast<std::size_t>(currency)>=reportSnapshot->currencies.size() || period<0 || static_cast<std::size_t>(period)>=reportSnapshot->periods.size())throw std::invalid_argument("Choose a report amount.");
        const auto& c=reportSnapshot->currencies[static_cast<std::size_t>(currency)];
        if(row< -1 || (row>=0 && static_cast<std::size_t>(row)>=c.rows.size()))throw std::invalid_argument("Choose a report category.");
        const auto* category=row<0?nullptr:&c.rows[static_cast<std::size_t>(row)];
        const auto& cell=category?category->cells[static_cast<std::size_t>(period)]:c.totals[static_cast<std::size_t>(period)];
        openReportDrill(c,period,category?&category->category:nullptr,&cell);
    }
    void openReportDrill(const reports::Result& currency,int period,const reports::Category* category,const reports::Cell* cell){
        if(!reportLedgerActive){reportPriorFilter=filter;reportPriorSort=sort;reportPriorDescending=descending;reportPriorAccount=gateway->repository().account().identity;}
        reportMembers.clear();reportRowInfo.clear();
        reportLedgerActive=true;reportPeriod=period;reportTotal=!category;reportCategory=category?category->id:"";reportCurrency=currency.currency.definition_id();
        filter.clear();cachedView.reset();selection.clear();selectionAnchor.reset();selectionFocus.reset();selected.clear();selectedBatch.clear();
        QVariantList details;
        if(cell)for(auto index:cell->entries){const auto& e=reportSnapshot->entries[index];
            reportMembers.insert_or_assign(imports::Occurrence{e.batch,e.ordinal},e.account);
            // Negation may overflow even when cancellation makes a cell valid.
            // Format signed spending directly from the decimal string in that case.
            auto amount=money(e.amount,amountFormat);if(e.amount.units()<0)amount.remove(0,1);else if(e.amount.units()>0)amount.prepend('-');
            QString label="Uncategorized";for(const auto& row:currency.rows)if(row.category.id==e.category){label=text(row.category.name);break;}
            details.push_back(QVariantMap{{"date",dateText(e.date)},{"account",text(e.account_name)},{"payee",text(e.payee)},{"memo",text(e.memo)},{"category",label},{"amount",amount},{"accepted",e.committed}});
        }
        const auto& range=reportSnapshot->periods[static_cast<std::size_t>(period)];
        const QVariantMap key{{"currency",text(reportCurrency)},{"category",text(reportCategory)},{"total",reportTotal},
            {"period",period},{"periodKey",reportPeriodKey(reportSnapshot->definition,static_cast<std::size_t>(period))}};
        reportDetails={{"title",category?text(category->name):QString("Total")},{"period",text(range.label)+" · "+dateText(range.start)+" – "+dateText(range.end)},
            {"currency",text(currency.currency.code())},{"total",money(cell?cell->amount:Money(0,currency.currency),amountFormat)},{"rows",details},{"cell",key}};
    }

    void buildReportLedger(app::OperationContext* context) {
        app::OperationContext refreshContext;
        if(!context)context=&refreshContext;
        auto& repo=gateway->repository();
        if(reportResult.value("stale").toBool() && reportSnapshot && context){
            const auto definition=reportSnapshot->definition;
            try {showReport(definition,*context);reportDetails.remove("refreshError");}
            catch(const std::exception&){reportDetails["refreshError"]="The report could not refresh. Return to the report and choose Refresh.";}
        }
        if(!reportSnapshot)return;
        const auto result=std::find_if(reportSnapshot->currencies.begin(),reportSnapshot->currencies.end(),[&](const auto& c){return c.currency.definition_id()==reportCurrency;});
        if(result==reportSnapshot->currencies.end())throw std::runtime_error("The report currency is no longer available.");
        const reports::Cell* cell=nullptr;
        if(reportTotal)cell=&result->totals.at(static_cast<std::size_t>(reportPeriod));
        else for(const auto& row:result->rows)if(row.category.id==reportCategory)cell=&row.cells.at(static_cast<std::size_t>(reportPeriod));
        std::map<imports::Occurrence,std::vector<Money>> contributions;
        std::map<imports::Occurrence,QStringList> allocations;
        // The last allocation can leave a category after editing or applying a rule.
        reportDetails["total"]=money(cell?cell->amount:Money(0,result->currency),amountFormat);
        if(cell){
            for(auto i:cell->entries){const auto& e=reportSnapshot->entries[i];const imports::Occurrence id{e.batch,e.ordinal};contributions[id].push_back(e.amount);allocations[id].push_back(text(e.allocation));}
        }
        std::vector<app::LedgerRow> rows;reportRowInfo.clear();
        std::set<std::int64_t> accounts;for(const auto& [id,account]:reportMembers)accounts.insert(account);
        // transfers() only includes links for the open account. Collect each shown account.
        std::map<std::tuple<std::int64_t,imports::Occurrence,std::string>,std::string> transferCategories;
        AccountRestore restore(repo);
        for(auto account:accounts){
            if(context)context->checkpoint();restore.select(account);const auto acct=repo.account();
            const auto labels=transferCategoryLabels(repo);transferCategories.insert(labels.begin(),labels.end());
            for(auto row:repo.current_ledger()){
                const auto member=reportMembers.find(row.identity);if(member==reportMembers.end() || member->second!=account)continue;
                auto values=row.draft.transaction.allocations();
                for(auto& allocation:values){
                    const auto transfer=transferCategories.find({account,row.identity,allocation.identity});
                    allocation.category=transfer==transferCategories.end()?allocationMap(allocation,categoryById,amountFormat).value("categoryDisplay").toString().toStdString():transfer->second;
                }
                row.draft.transaction=row.draft.transaction.corrected(row.draft.transaction.effective_total(),std::move(values));
                const auto amounts=contributions.find(row.identity);QString included="0";
                if(amounts!=contributions.end()){
                    const auto total=imports::sum(result->currency,amounts->second);included=money(total,amountFormat);
                    if(total.units()<0)included.remove(0,1);else if(total.units()>0)included.prepend('-');
                }
                reportRowInfo[reportKey(row.identity)]=QVariantMap{{"account",text(acct.name)},{"accountId",QString::number(account)},{"included",included},{"matches",amounts!=contributions.end()},{"allocations",allocations[row.identity]}};
                rows.push_back(std::move(row));
            }
        }
        restore.restore();
        auto account=repo.account();account.currency=result->currency;account.opening=Money(0,result->currency);
        app::LedgerSearch query(filter.toStdString(),QDate::currentDate().year(),dateFormat);
        std::map<imports::Occurrence,std::string> sources;
        std::size_t sourceBytes=0;
        const auto lookup=[&](const imports::Occurrence& id)->std::optional<std::string_view>{
            if(id.batch.empty())return {};
            auto found=sources.find(id);
            if(found==sources.end()){
                AccountRestore sourceRestore(repo);sourceRestore.select(reportMembers.at(id));
                const auto original=repo.imported_original(id);if(!original)return {};
                auto bytes=repo.record_evidence(*original);
                if(bytes.size()>256*1024*1024-sourceBytes)throw std::runtime_error("Search source budget exceeds 256 MiB");
                sourceBytes+=bytes.size();found=sources.emplace(id,std::move(bytes)).first;
                sourceRestore.restore();
            }
            return found->second;
        };
        const bool byAccount=sort==6;
        auto view=app::search_ledger(account,std::move(rows),query,byAccount?0:std::min(sort,4),byAccount?true:descending,lookup,[&]{return context && context->state.load()==app::OperationContext::requested;});
        std::erase_if(view.order,[&](auto i){return view.rows[i].identity.batch.empty();});
        // Account is display data on the report list. Group by it after the date order,
        // so one account's rows stay together with the newest date first.
        if(byAccount){
            const auto key=[&](std::size_t index){
                const auto info=reportRowInfo.value(reportKey(view.rows[index].identity)).toMap();
                return std::pair{info.value("account").toString().toStdString(),info.value("accountId").toString().toLongLong()};
            };
            std::stable_sort(view.order.begin(),view.order.end(),[&](std::size_t a,std::size_t b){
                const auto left=key(a),right=key(b);if(left==right)return false;return descending?right<left:left<right;
            });
        }
        cachedView=std::make_shared<const app::LedgerView>(std::move(view));
    }

    QVariantList categories,categoryHistory;
    QVariantMap categoryById,categorySelected,categoryPreview,categoryReceipt;
    std::optional<app::CategoryPreview> preparedCategory;
    std::optional<app::ActionToken> categoryDeletionToken,accountDeletionToken;
    std::int64_t accountDeletionIdentity=0;
    bool accountDeletionClears=false;
    std::string categoryOperation;
    std::int64_t catalogRevision=0;bool catalogLoaded=false;
    QVariantList rules,ruleTombstones;
    QVariantMap rulePreview,ruleReceipt,rulePrefill;
    std::optional<app::RuleApplyRequest> preparedApply;
    std::optional<app::AccountRuleRequest> preparedAccountApply;
    std::string ruleApplyOperation;
    QVariantMap reapplyPreview,reapplyReceipt;
    std::optional<app::RuleReapplyPreview> preparedReapply;
    std::string reapplyOperation;
    std::int64_t ruleRevision=0;bool rulesLoaded=false;
    std::optional<app::ImportGroup> durableGroup(std::string_view id) {
        try{return gateway->repository().import_group_outcome(id);}catch(...){gateway->close();active=false;selected.clear();selectedBatch.clear();preparedImport.reset();preparedMappings.reset();importPlan.clear();throw std::runtime_error("iSpentIt could not confirm whether the import was saved. Reopen the file and check the imported transactions before trying again.");}
    }
    app::ImportGroup resumeGroup(std::string_view id,app::OperationContext& context) {
        try{return gateway->repository().resume_import_group(id,context);}catch(...){const auto failure=std::current_exception();const auto saved=durableGroup(id);if(saved && (saved->state==app::GroupState::reviewing || saved->state==app::GroupState::started))return *saved;try{std::rethrow_exception(failure);}catch(const app::OperationCancelled&){try{gateway->repository().cleanup_incomplete_imports(id);}catch(...){gateway->close();active=false;throw std::runtime_error("Interrupted import cleanup failed. Reopen to retry cleanup before making further changes.");}throw app::OperationCancelled("Import cancelled. You can import the file again.");}}
    }
    void automaticReview(const std::vector<std::string>& batches,app::OperationContext& context) {
        auto& repo=gateway->repository();
        const bool merges=automaticReviewPreference("AutoMerge");
        const bool links=automaticReviewPreference("AutoLink");
        if(!merges && !links && repo.pending_review_links().empty())return;
        // The import is already saved. These pairs share its Undo step, so they
        // commit together. Cancel rolls the pairs back and leaves the import.
        auto sealed=app::OperationContext::sealed;
        if(context.state.compare_exchange_strong(sealed,app::OperationContext::available))context.observeState();
        auto note=[&](const QString& sentence){if(!importFeedback.isEmpty() && !importFeedback.endsWith('.'))importFeedback+='.';importFeedback+=sentence;};
        try {
            context.checkpoint("Checking duplicate and transfer suggestions");
            const auto result=repo.review_completed_import(identity(),batches,merges,links,context);
            if(result.merged || result.linked)
                note(QString(" Automatically merged %1 %2 and linked %3 %4.").arg(result.merged).arg(result.merged==1?"pair":"pairs").arg(result.linked).arg(result.linked==1?"transfer":"transfers"));
            if(result.reopened)
                note(result.reopened==1
                    ?QString(" A new transaction could match an automatically linked transfer. Choose the match in Review.")
                    :QString(" New transactions could match %1 automatically linked transfers. Choose the matches in Review.").arg(result.reopened));
        }catch(const app::OperationCancelled&){
            context.state.store(app::OperationContext::sealed);context.observeState();
            note(" The import was saved. Automatic matching was not saved. Review the remaining matches.");
        }catch(const app::OperationOutcomeUnknown&){throw;}
        catch(const std::exception& error){
            throw std::runtime_error("The import was saved. Automatic matching was not saved. Review the remaining matches. "+std::string(error.what()));
        }
    }
    void automaticReviewSource(const std::string& source,app::OperationContext& context) {
        for(const auto& group:gateway->repository().import_groups())if(group.id==source){
            std::vector<std::string> batches;for(const auto& member:group.accounts)batches.push_back(member.batch);
            automaticReview(batches,context);return;
        }
        automaticReview({source},context);
    }
    void catalog() {
        PresentationRead observation{diagnosticPresentationFailed};
        diag::cache(diag::Code::catalog,catalogLoaded?diag::EventKind::cache_hit:diag::EventKind::cache_miss);
        if(catalogLoaded)return;
        categories.clear();categoryById.clear();catalogRevision=0;
        auto& repo=gateway->repository();
        if(!repo.categories_supported()){catalogLoaded=true;return;}
        const auto current=repo.category_catalog();catalogRevision=current.revision;
        for(const auto& c:current.categories) {
            const CategoryDefinition* parent=nullptr;
            if(!c.parent.empty())for(const auto& p:current.categories)if(p.identity==c.parent){parent=&p;break;}
            const bool archived=c.archived || (parent && parent->archived);
            const auto categoryPath=parent?parent->name+": "+c.name:c.name;
            QVariantMap value{{"id",text(c.identity)},{"name",text(c.name)},{"parent",text(c.parent)},{"path",text(categoryPath)},
                {"createdOrder",QString::number(current.creation_order.at(c.identity))},
                {"income",c.income},{"group",c.kind==CategoryKind::group},{"archived",archived},{"ownArchived",c.archived},{"deleted",c.deleted},
                {"assignable",c.kind==CategoryKind::leaf && !archived && !c.deleted},{"revision",QString::number(c.revision)}};
            categories.push_back(value);categoryById[text(c.identity)]=value;
        }
        auto accounts=repo.accounts();const auto archived=repo.archived_accounts();accounts.insert(accounts.end(),archived.begin(),archived.end());
        const auto aliases=repo.account_aliases();
        QVariantList accountCategories,accountNames;
        for(const auto& account:accounts) {
            QStringList names;for(const auto& alias:aliases)if(alias.account==account.identity && alias.name!=account.name)names.push_back(text(alias.name));
            QVariantMap value{{"id","@account:"+QString::number(account.identity)},{"account",true},{"accountId",QString::number(account.identity)},
                {"name",text(account.name)},{"path",text(account.name)},{"aliases",names.join("; ")},{"createdOrder",QString::number(account.identity)},
                {"currencyDefinition",text(account.currency.definition_id())},
                {"archived",account.archived},{"deleted",false},{"assignable",false},{"group",false}};
            accountCategories.push_back(value);
            for(const auto& alias:aliases)if(alias.account==account.identity)accountNames.push_back(QVariantMap{{"name",text(alias.name)},{"display",text(account.name)},{"accountId",QString::number(account.identity)}});
        }
        categoryById["@accounts"]=accountCategories;categoryById["@aliases"]=accountNames;
        catalogLoaded=true;
    }
    void selectCategory(std::string_view id) {
        PresentationRead observation{diagnosticPresentationFailed};
        catalog();categorySelected=categoryById.value(text(id)).toMap();categoryHistory.clear();
        if(categorySelected.isEmpty())throw std::invalid_argument("Choose an existing category");
        for(const auto& item:gateway->repository().category_history(id)) {
            categoryHistory.prepend(QString("%1 → %2 · group: %3 · %4")
                .arg(item.before?text(item.before->name):"(new)",text(item.after.name),item.after.parent.empty()?QString("Standalone"):categoryById.value(text(item.after.parent)).toMap().value("path",text(item.after.parent)).toString(),item.after.deleted?"Deleted":item.after.archived?"Archived":"Active"));
        }
    }
    QVariantList history,entryHistory;
    QString historyTitle,historyCursor,historyFocus,historyFocusBatch,historyNotice;
    int historyFocusOrdinal=-1;
    bool historyMore=false,historyLoaded=false;
    std::optional<app::EntryToken> selectedCommittedToken;
    std::optional<app::ChangePreview> preparedChange;
    std::string preparedOperation;
    void clearRules(){rules.clear();ruleTombstones.clear();rulePreview.clear();ruleReceipt.clear();rulePrefill.clear();preparedApply.reset();preparedAccountApply.reset();ruleApplyOperation.clear();preparedReapply.reset();reapplyOperation.clear();reapplyPreview.clear();reapplyReceipt.clear();ruleRevision=0;rulesLoaded=false;}
    void clearChanges() {categoryDeletionToken.reset();accountDeletionToken.reset();accountDeletionIdentity=0;accountDeletionClears=false;cachedUndo.reset();cachedUndoLabel.clear();cachedUndoChange.clear();newManual.reset();newManualId.clear();revealManual.reset();reviewLinkPreview.clear();linkExclusionPreview.clear();preparedLinkExclusion.reset();transferReceipt.clear();transferCandidates.clear();candidateLink.clear();transferMergePreview.clear();preparedMerge.reset();mergeOperation.clear();bulkPreview.clear();bulkReceipt.clear();deletionPreview.clear();preparedBulk.reset();bulkOperation.clear();categories.clear();categoryById.clear();categorySelected.clear();categoryHistory.clear();categoryPreview.clear();categoryReceipt.clear();preparedCategory.reset();categoryOperation.clear();catalogLoaded=false;clearRules();selectedCommittedToken.reset();preparedChange.reset();preparedOperation.clear();changePreview.clear();changeReceipt.clear();history.clear();entryHistory.clear();historyTitle.clear();historyCursor.clear();historyFocus.clear();historyFocusBatch.clear();historyFocusOrdinal=-1;historyNotice.clear();historyMore=false;historyLoaded=false;}
    QString historyMoney(const app::HistoryMoney& value) const {
        if(value.definition.empty())return {};
        return money(Money(value.units,Currency::from_definition(value.definition)),amountFormat);
    }
    QString historyChangeText(const app::HistoryFieldChange& change) const {
        if(change.named_only)return text(change.field);
        const auto side=[&](bool after){
            if(change.kind==app::HistoryFieldKind::date)return dateText(after?change.after_text:change.before_text);
            if(change.kind==app::HistoryFieldKind::money)return historyMoney(after?change.after_money:change.before_money);
            return text(after?change.after_text:change.before_text);
        };
        return text(change.field)+": "+side(false)+" → "+side(true);
    }
    QString historyConfirmChange(const std::vector<app::HistoryFieldChange>& changes) const {
        if(changes.empty())return {};
        if(changes.front().named_only){QStringList names;for(const auto& change:changes)names.push_back(text(change.field));return "Fields: "+names.join(", ")+".";}
        QStringList lines;for(const auto& change:changes)lines.push_back(historyChangeText(change)+".");return lines.join(" ");
    }
    QString historyBalanceText(const app::HistoryBalance& balance) const {
        if(balance.kind==app::HistoryBalanceKind::delta && !balance.change.definition.empty()){
            if(balance.change.units==0)return {};
            return text(Currency::from_definition(balance.change.definition).code())+" balance change: "+historyMoney(balance.change);
        }
        if(balance.kind==app::HistoryBalanceKind::absolute && !balance.before.definition.empty() && !balance.change.definition.empty() && !balance.after.definition.empty()){
            if(balance.change.units==0 && balance.before.units==balance.after.units && balance.before.definition==balance.after.definition)return {};
            return balanceImpact(Money(balance.before.units,Currency::from_definition(balance.before.definition)),Money(balance.change.units,Currency::from_definition(balance.change.definition)),Money(balance.after.units,Currency::from_definition(balance.after.definition)),amountFormat);
        }
        if(balance.kind==app::HistoryBalanceKind::rescale)return "Account balance: "+historyMoney(balance.before)+" → "+historyMoney(balance.after);
        return {};
    }
    QVariantMap historyActionMap(const app::HistoryActionView& action) const {
        QStringList accounts;for(const auto& name:action.accounts)accounts.push_back(text(name));
        QVariantList accountList;for(const auto& name:accounts)accountList.push_back(name);
        QVariantList changes;for(const auto& change:action.changes)changes.push_back(QVariantMap{{"field",text(change.field)},{"text",historyChangeText(change)}});
        QVariantList members;
        for(const auto& member:action.members){
            const auto amount=historyMoney(member.amount);
            QString category;QVariantList splitLines;
            if(member.splits.size()==1)category=text(member.splits.front().category);
            else for(const auto& split:member.splits){
                QStringList bits;bits.push_back(split.category.empty()?QString("Uncategorized"):text(split.category));
                if(!split.memo.empty())bits.push_back(text(split.memo));
                const auto splitAmount=historyMoney(split.amount);if(!splitAmount.isEmpty())bits.push_back(splitAmount);
                splitLines.push_back(bits.join(" · "));
            }
            QStringList parts{dateText(member.date),text(member.payee)};if(!category.isEmpty())parts.push_back(category);parts.push_back(amount);parts.push_back(text(member.state));
            const auto memo=text(member.memo);
            QVariantList memberChanges;for(const auto& change:member.changes)memberChanges.push_back(QVariantMap{{"field",text(change.field)},{"text",historyChangeText(change)}});
            members.push_back(QVariantMap{{"batch",text(member.batch)},{"ordinal",static_cast<int>(member.ordinal)},{"date",dateText(member.date)},{"payee",text(member.payee)},{"memo",memo},{"memoLine",memo.isEmpty()?QString():QString("Memo: ")+memo},{"amount",amount},{"state",text(member.state)},{"inLedger",member.in_ledger},{"line",parts.join(" · ")},{"splits",splitLines},{"changes",memberChanges}});
        }
        const auto summary=text(action.label)+(action.count>0?QString(" · %1 transaction%2").arg(action.count).arg(action.count==1?"":"s"):QString{});
        return {{"id",text(action.id)},{"sequence",QString::number(action.sequence)},{"label",text(action.label)},{"count",static_cast<qlonglong>(action.count)},{"accounts",accounts.join(", ")},{"accountList",accountList},{"summary",summary},{"balance",historyBalanceText(action.balance)},{"changes",changes},{"members",members},{"listsTransactions",action.lists_transactions},{"undoable",action.undoable},{"undoWait",text(action.undo_wait)},{"kind",static_cast<int>(action.kind)}};
    }
    void listHistory(std::int64_t before=0,bool append=false,const std::optional<imports::Occurrence>& focus=std::nullopt) {
        PresentationRead observation{diagnosticPresentationFailed};
        auto& repo=gateway->repository();
        const auto page=repo.account_change_history(0,before,50,focus);
        if(!append){history.clear();historyNotice.clear();historyFocus.clear();historyFocusBatch.clear();historyFocusOrdinal=-1;}
        for(const auto& action:page.actions)history.push_back(historyActionMap(action));
        historyMore=page.more;historyLoaded=true;
        if(!page.actions.empty())historyCursor=QString::number(page.actions.back().sequence);else if(!append)historyCursor.clear();
        if(!focus)return;
        historyFocus=text(page.focus);historyFocusBatch=text(focus->batch);historyFocusOrdinal=static_cast<int>(focus->ordinal);
        if(page.focus.empty() && !append)historyNotice="This transaction has no changes before you close this file.";
        else if(!page.focus.empty())historyNotice.clear();
    }
    // Session-local reads. An edit can recover the previous ledger only with
    // a storage receipt confirming a single balance-neutral draft replacement.
    QVariantMap metadata;
    QString metadataSelection;
    std::optional<app::Account> cachedAccount;
    std::shared_ptr<std::vector<app::LedgerRow>> cachedLedger;
    std::shared_ptr<const app::LedgerView> cachedView;
    struct LedgerTotals {
        std::vector<std::pair<std::int64_t,Money>> balances;
        std::map<std::int64_t,std::size_t> unaccepted;
        std::int64_t account=0;
        std::optional<Money> committed,projected;
        std::map<std::string,app::ImportResult> imports;
    };
    std::shared_ptr<LedgerTotals> totals;
    std::optional<app::LedgerDraftUpdate> ledgerUpdate;
    struct EditBase {
        std::int64_t account;
        std::shared_ptr<std::vector<app::LedgerRow>> ledger;
        std::shared_ptr<const app::LedgerView> view;
        std::shared_ptr<LedgerTotals> totals;
    };
    std::optional<EditBase> editBase(const QString& action) const {
        if(action!="release_transfer_batch" && action!="save" && action!="set_memo_selection" && action!="rename_payee_selection" &&
           action!="rules_save" && action!="rules_account_apply")return {};
        if(!active || reportLedgerActive || newManual || revealManual || !cachedAccount || !cachedLedger || !cachedView)return {};
        return EditBase{cachedAccount->identity,cachedLedger,cachedView,totals};
    }
    int refreshLedger(const EditBase& base) {
        if(!ledgerUpdate || !active || reportLedgerActive || newManual || revealManual || cachedView || cachedLedger)return -1;
        const auto& id=ledgerUpdate->identity;
        auto& repo=gateway->repository();
        if(!repo.account_selected() || repo.account().identity!=base.account || cachedLinkedRows.contains(id))return -1;
        auto& rows=*base.ledger;
        const auto row=std::find_if(rows.begin(),rows.end(),[&](const auto& value){return value.identity==id;});
        auto& edit=ledgerUpdate->draft;
        if(row==rows.end() || row->committed || row->draft.date!=edit.date ||
           row->draft.transaction.effective_total()!=edit.transaction.effective_total() ||
           edit.transaction.allocations().size()!=1)return -1;
        catalog();
        if(repo.categories_supported()){
            auto parts=edit.transaction.allocations();
            auto& part=parts.front();
            part.category=str(allocationMap(part,categoryById,amountFormat).value("categoryDisplay"));
            edit.transaction=edit.transaction.corrected(edit.transaction.effective_total(),std::move(parts));
        }
        const bool payeeOrderChanged=sort==1 && row->draft.payee!=edit.payee;
        row->draft=std::move(edit);
        cachedLedger=base.ledger;
        totals=base.totals;
        // Recompute membership and ordering when a filter or sort can move the row.
        if(!filter.isEmpty() || payeeOrderChanged || sort==2)return -1;
        const auto& view=*base.view;
        const auto position=std::find_if(view.order.begin(),view.order.end(),[&](auto i){return view.rows[i].identity==id;});
        if(position==view.order.end())return -1;
        // The GUI still owns the old immutable view until the worker publishes.
        auto next=std::make_shared<app::LedgerView>(view);
        next->rows[*position]=*row;
        cachedView=std::move(next);
        return static_cast<int>(position-view.order.begin());
    }
    std::set<imports::Occurrence> cachedLinkedRows;
    bool deferReview=false;
    std::optional<imports::DraftRow> newManual;
    std::string newManualId;
    std::optional<imports::Occurrence> revealManual;
    struct PendingManualTransferEdit {
        imports::Occurrence id;
        std::int64_t revision;
        imports::DraftRow draft;
        app::ManualTransferEdit request;
        std::string confirmation;
    };
    std::optional<PendingManualTransferEdit> pendingManualTransferEdit;

    void acceptEdit(const imports::DraftRow& edit,app::OperationContext& context,std::optional<app::ManualTransferEdit> transfer={}) {
        auto& repo=gateway->repository();const imports::Occurrence id{selectedBatch,selectedOrdinal};
        const auto operation=identity();
        try {
            if(transfer){
                const auto result=repo.edit_manual_transfer(operation,id,selectedRevision,edit,*transfer);
                if(!result.confirmation.empty()){
                    transfer->confirmed_generation=result.generation;
                    pendingManualTransferEdit=PendingManualTransferEdit{id,selectedRevision,edit,std::move(*transfer),result.confirmation};
                    diagnosticUnchanged=true;
                    return;
                }
            }else ledgerUpdate=repo.edit_transaction(operation,id,selectedRevision,selectedCommittedToken,edit).ledger_update;
        }
        catch(...) {const auto failure=std::current_exception();std::optional<app::ReviewReceipt> outcome;
            try {outcome=repo.review_outcome(operation);}catch(...){throw app::OperationOutcomeUnknown();}
            if(!outcome)std::rethrow_exception(failure);
        }
        observedSaved();
        selection={id};selectionFocus=id;selectionAnchor=id;
        try {inspect(id.batch,id.ordinal,context);if(historyLoaded)listHistory();}
        catch(...) {gateway->close();active=false;selected.clear();selectedBatch.clear();throw std::runtime_error("Edit was saved, but its view could not be refreshed. Reopen and inspect the transaction before retrying.");}
    }
    void invalidate() {if(!reportResult.isEmpty())reportResult["stale"]=true;if(!reportLedgerActive)reportDetails.clear();diag::cache(diag::Code::ledger,diag::EventKind::invalidated);catalogLoaded=false;rulesLoaded=false;metadata.clear();cachedAccount.reset();cachedLedger.reset();cachedView.reset();totals.reset();ledgerUpdate.reset();}
    std::string selectedBatch;
    std::size_t selectedOrdinal=0;
    std::int64_t selectedRevision=0;
    // Commit identity is deterministic for a batch revision, so restart retries
    // resolve the same durable operation without storing local financial metadata.
    explicit Worker(std::unique_ptr<app::DocumentGateway> g):gateway(std::move(g)){}
    void loadRules() {
        PresentationRead observation{diagnosticPresentationFailed};
        rules.clear();ruleTombstones.clear();ruleRevision=0;rulePrefill.clear();
        auto& repo=gateway->repository();
        if(!repo.rules_supported()){rulesLoaded=true;return;}
        const auto image=repo.rule_image();ruleRevision=image.revision;
        for(const auto& rule:image.ordered)rules.push_back(ruleMap(rule));
        for(const auto& tomb:repo.rule_tombstones()){auto map=ruleMap(app::RuleDefinitionImage{tomb.identity,tomb.label,false,tomb.scope,tomb.input,tomb.expression,tomb.actions});map["version"]=QString::number(tomb.version);ruleTombstones.push_back(map);}
        rulesLoaded=true;
    }
    QString ruleLabel(const QString& id) const {
        for(const auto& value:rules){const auto map=value.toMap();if(map.value("id").toString()==id){const auto label=map.value("label").toString();return label.isEmpty()?id:label;}}
        for(const auto& value:ruleTombstones){const auto map=value.toMap();if(map.value("id").toString()==id){const auto label=map.value("label").toString();return label.isEmpty()?id:label;}}
        return id;
    }
    void attachRules(app::ImportRepository& repo,const imports::Occurrence& id,app::OperationContext& context) {
        selected["ruleAssignments"]=QVariantList{};selected["ruleMatchError"]=QString();selected["winnerLines"]=QVariantList{};selected["ruleExplanations"]=QVariantList{};
        if(!repo.rules_supported())return;
        try {
            if(!rulesLoaded)loadRules();
            const auto match=repo.match_saved_rules(id,context);
            if(!match.error.empty())selected["ruleMatchError"]=QString("Couldn’t check rules for this transaction. You can still edit it.");
            QVariantList winners;for(const auto& line:match.winner_lines)winners.push_back(text(line));selected["winnerLines"]=winners;
            QVariantList explanations;
            for(const auto& item:match.explanations){
                const auto ruleId=text(item.contribution.rule);
                explanations.push_back(QVariantMap{{"rule",ruleId},{"version",QString::number(item.contribution.version)},{"label",ruleLabel(ruleId)},{"field",text(item.field)},
                    {"effect",effectName(item.effect)},{"wording",effectWording(item.effect)},{"allocation",item.allocation?QVariant(static_cast<int>(*item.allocation)):QVariant()}});
            }
            selected["ruleExplanations"]=explanations;
            QVariantList assignments;
            for(const auto& item:match.assignments) {
                const auto ruleId=text(item.mark.identity);
                const bool available=std::any_of(rules.begin(),rules.end(),[&](const auto& value){return value.toMap().value("id").toString()==ruleId;});
                assignments.push_back(QVariantMap{{"rule",ruleId},{"label",ruleLabel(ruleId)},{"field",text(item.field)},{"available",available},{"scope",scopeName(item.scope)},{"allocation",item.allocation?QVariant(static_cast<int>(*item.allocation)):QVariant()}});
            }
            selected["ruleAssignments"]=assignments;
        } catch(const app::OperationCancelled&){throw;}
        catch(const app::OperationOutcomeUnknown&){throw;}
        catch(const std::exception&){selected["ruleMatchError"]=QString("Couldn’t check rules for this transaction. You can still edit it.");}
    }
    void decorateSelectedTransfers(app::ImportRepository& repo,const std::vector<app::TransferView>& links) {
        auto current=selected.value("draft").toMap();auto splits=current.value("splits").toList();
        const imports::Occurrence entry{str(selected.value("batch")),static_cast<std::size_t>(selected.value("ordinal").toUInt())};
        const auto account=repo.account().identity;
        std::map<std::int64_t,QString> names;
        for(const auto& link:links) {
            if(link.link.unresolved || link.link.destination_released || link.link.origin.state==transfers::State::removed || link.link.destination.state==transfers::State::removed)continue;
            for(const auto* side:{&link.link.origin,&link.link.destination}) {
                if(side->endpoint.account!=account || side->endpoint.entry!=entry)continue;
                if(names.empty()){
                    for(const auto& item:repo.accounts())names[item.identity]=text(item.name);
                    for(const auto& item:repo.archived_accounts())names[item.identity]=text(item.name);
                }
                const auto other=side==&link.link.origin?link.link.destination.endpoint.account:link.link.origin.endpoint.account;
                for(auto& value:splits){auto part=value.toMap();if(part.value("allocationId").toString()!=text(side->endpoint.allocation))continue;
                    // Display metadata only: never replace the stored category in an edit.
                    part["categoryDisplay"]=names.at(other)+" [Account]";
                    part["transferAmount"]=true;value=part;
                }
            }
        }
        current["splits"]=splits;selected["draft"]=current;
    }
    enum class Inspection { requested, restore_account };
    void inspect(std::string batch,std::size_t ordinal,app::OperationContext& context,
                 Inspection inspection=Inspection::requested) {
        if(newManual && batch==newManualId)return;
        const bool restoring=inspection==Inspection::restore_account;
        PresentationRead observation{diagnosticPresentationFailed};
        if(reportLedgerActive)reportSelectAccount({batch,ordinal});
        auto& repo=gateway->repository(); const auto acct=repo.account();catalog();
        if(batch.starts_with("~transfer-")){
            for(const auto& value:repo.transfers())for(const auto* side:{&value.link.origin,&value.link.destination})if(side->endpoint.account==acct.identity && side->endpoint.entry==imports::Occurrence{batch,ordinal}){
                if(restoring && (side->state==transfers::State::removed || side->proposed_evidence))continue;
                selectedBatch=batch;selectedOrdinal=ordinal;selectedCommittedToken.reset();
                const bool standalone=(value.link.unresolved || value.link.destination_released) && side->accepted_unmatched;
                const auto category=side==&value.link.origin && !value.link.origin_category.empty()?value.link.origin_category:standalone?"":"Transfer";
                Allocation allocation{category,value.memo,side->amount,{},side->endpoint.allocation};
                selected={{"batch",text(batch)},{"ordinal",static_cast<int>(ordinal)},{"editable",false},{"localTransfer",true},{"transferId",text(value.link.identity)},{"committed",side->state==transfers::State::committed},{"source",side->manually_entered?"Manually entered; no imported source":"Generated counterpart; no imported source"},{"draft",draft(imports::DraftRow{side->date,value.payee,value.memo,Transaction::manual(side->amount,{allocation})},categoryById,dateFormat,amountFormat)}};
                const auto& origin=value.link.origin;
                if(side==&value.link.destination && !origin.endpoint.entry.batch.starts_with("~transfer-")){
                    const bool edit_manual=origin.state==transfers::State::draft && origin.ledger_entry &&
                        origin.manually_entered && !value.link.unresolved && !value.link.destination_released;
                    if(edit_manual || (side->state==transfers::State::draft &&
                       !value.link_has_bank_match && transfers::draft_date_editable(value.link,origin))){
                        selected["transferDateOrigin"]=QVariantMap{{"counterpartAccount",QString::number(origin.endpoint.account)},
                            {"counterpartBatch",text(origin.endpoint.entry.batch)},{"counterpartOrdinal",static_cast<int>(origin.endpoint.entry.ordinal)}};
                        selected["transferOriginFullyEditable"]=edit_manual;
                    }
                    else if(value.link_has_bank_match || origin.attached_evidence || origin.proposed_evidence || side->attached_evidence || side->proposed_evidence)
                        selected["transferDateLocked"]=true;
                }
                QVariantList origins;
                if(!value.link.unresolved && side==&value.link.origin)origins.push_back(QVariantMap{{"allocation",text(side->endpoint.allocation)},{"link",text(value.link.identity)}});
                selected["transferOrigins"]=origins;decorateSelectedTransfers(repo,repo.transfers());return;
            }
            if(restoring)return;
            throw std::invalid_argument("Transfer entry is unavailable");
        }
        const auto all=repo.batches();
        const auto found=std::find_if(all.begin(),all.end(),[&](const auto& b){return b.id==batch;});
        if(found==all.end() || ordinal>=found->count) {
            if(restoring)return;
            throw std::invalid_argument("Choose a record in this import");
        }
        if(restoring && found->state==app::BatchState::discarded)return;
        auto row=repo.row({batch,ordinal});
        if(restoring && row.excluded_by_clear)return;
        const auto original=repo.imported_original({batch,ordinal});
        const auto source=original?repo.row(*original).source:row.source;
        const auto raw=original?repo.record_evidence(*original):std::string{};
        selectedCommittedToken.reset();
        selectedBatch=batch; selectedOrdinal=ordinal; selectedRevision=found->revision;
        selected={{"batch",text(batch)},{"ordinal",static_cast<int>(ordinal)},{"editable",false},
            {"source",evidencePreview(raw)},{"manual",row.source.format=="manual"},{"hasImportedOriginal",original.has_value()}};
        if(source.diagnostic) selected["diagnostic"]=text(qif::message(*source.diagnostic));
        const bool repeatedPayee=source.format=="qif" && source.uninterpreted==qif::repeated_payee_evidence;
        QStringList classes;
        if(!source.source_class.empty())classes<<"Record class: "+text(source.source_class);
        if(source.has_source_splits)for(std::size_t i=0;i<source.source_allocation_fields.size();++i)if(!source.source_allocation_fields[i].class_label.empty())classes<<QString("Split %1 class: ").arg(i+1)+text(source.source_allocation_fields[i].class_label);
        selected["sourceClasses"]=classes.join(" · ");
        // Copy only parsed, supported evidence. Raw bytes remain separately visible;
        // an unavailable source date must never be replaced by a guessed value.
        QVariantList fields;
        const auto add=[&](QString label,QString field,QString value,int split=-1) {
            fields.push_back(QVariantMap{{"label",label},{"field",field},{"value",value},{"split",split}});
        };
        const auto format=source.format.empty()?"qif":source.format;
        add("Format","format",text(format));
        add("Grammar","grammar",text(source.grammar.empty()?"qif":source.grammar));
        if(!source.fitid.empty()) add("FITID","fitid",text(source.fitid));
        if(!source.time_evidence.empty()) add("Time from imported file","time",text(source.time_evidence));
        if(!source.trntype.empty()) add("Transaction type","trntype",text(source.trntype));
        if(!repeatedPayee && !source.uninterpreted.empty()) add("Other details from imported file","uninterpreted",text(source.uninterpreted));
        if(source.transaction || source.repairable) {
            if(!source.date.empty()) add(format=="qif"?"Date (using selected display format)":"Date (calendar date in the file)","date",dateText(source.date));
            add("Payee","payee",text(source.payee));
            add("Memo","memo",text(source.memo));
            if(source.original_amount) add("Original total","total",money(*source.original_amount,amountFormat));
            for(std::size_t i=0;i<source.source_allocation_fields.size();++i) {
                const auto& a=source.source_allocation_fields[i];
                const auto prefix=QString("Source split %1 → editor split %1: ").arg(i+1);
                add(prefix+"category","category",text(a.category),static_cast<int>(i));
                add(prefix+"memo","memo",text(a.memo),static_cast<int>(i));
                if(a.amount)add(prefix+"amount","amount",money(*a.amount,amountFormat),static_cast<int>(i));
            }
        }
        selected["sourceFields"]=original?fields:QVariantList{};
        if(!row.draft) {
            if(row.excluded_by_clear){selected["diagnostic"]="This source contribution was discarded.";return;}
            if(source.repairable && !row.source.repairable) selected["diagnostic"]=selected["diagnostic"].toString()+" — record repair is not supported by this dataset.";
            if(row.source.repairable && found->state==app::BatchState::pending) {
                QVariantList splits;
                for(std::size_t i=0;i<source.source_allocation_fields.size();++i){const auto& a=source.source_allocation_fields[i];
                    const auto destination=qif::transfer_destination(a.category);
                    const auto label=destination?"Transfer destination: "+text(a.category):a.category.empty()?QString("Uncategorized"):"Unmapped: "+text(a.category);
                    splits.push_back(QVariantMap{{"category",text(a.category)},{"categoryDisplay",label},{"memo",text(a.memo)},{"amount",a.amount?money(*a.amount,amountFormat):QString{}},{"allocationId",QString("source-%1").arg(i)},{"categoryId",QString{}},{"bindingRevision",QString{}},{"sourceOrdinal",static_cast<int>(i)},{"categoryOwner","source"},{"memoOwner","source"},{"categoryTouched",false},{"memoTouched",false},{"categoryRule",QString{}},{"memoRule",QString{}},{"transferDestination",destination?text(std::string(*destination)):QString{}},{"transferLabel",(a.amount?money(*a.amount,amountFormat):QString("Unavailable"))+" · "+text(a.category)}});
                }
                selected["draft"]=QVariantMap{{"date",dateText(source.date)},{"payee",text(source.payee)},{"memo",text(source.memo)},
                    {"total",source.original_amount?money(*source.original_amount,amountFormat):QString{}},{"splits",splits},{"payeeOwner","source"},{"memoOwner","source"},{"payeeRule",QString{}},{"memoRule",QString{}}};
                selected["original"]=source.original_amount?money(*source.original_amount,amountFormat):QString("Unavailable");selected["editable"]=true;selected["repair"]=true;
                selected["diagnostic"]=selected["diagnostic"].toString()+" — enter a valid date, amount and splits, then save.";
            }
            attachRules(repo,{batch,ordinal},context);
            return;
        }
        selected["draft"]=draft(*row.draft,categoryById,dateFormat,amountFormat);
        if(row.matched_generated){selected["diagnostic"]="Already present as an accepted generated transfer. This import adds source ownership only.";selected["editable"]=false;return;}
        if(source.diagnostic) selected["diagnostic"]=selected["diagnostic"].toString()+" — saved interpretation repair; original diagnostic retained.";
        selected["original"]=original?(source.original_amount?money(*source.original_amount,amountFormat):QString("Unavailable")):QString();
        const bool pendingRow=found->state==app::BatchState::pending || row.restored_draft;
        const bool accepted=repo.transaction_accepted({batch,ordinal});
        selected["editable"]=pendingRow && !accepted;
        if((pendingRow || found->state==app::BatchState::protected_drafts) && !accepted &&
            !row.excluded_by_clear && row.decision.disposition!=imports::Disposition::duplicate &&
            app::has_repeated_payee_warning(row.source,*row.draft))
            selected["importWarning"]=text(qif::repeated_payee_warning);
        selected["decision"]=static_cast<int>(row.decision.disposition);
        selected["reviewStale"]=row.review_stale;
        if(row.review_stale) selected["diagnostic"]=selected.value("diagnostic").toString()+" Choose whether this is already imported or a separate transaction.";
        const auto transferLinks=repo.transfers();
        const auto accountAliases=repo.account_aliases();
        if(pendingRow)for(const auto& allocation:row.draft->transaction.allocations())if(qif::transfer_destination(allocation.category) || std::any_of(accountAliases.begin(),accountAliases.end(),[&](const auto& alias){return app::account_name_matches(alias.name,allocation.category);})) {
            const transfers::Endpoint endpoint{acct.identity,{batch,ordinal},allocation.identity};bool resolved=false;
            for(const auto& value:transferLinks)for(const auto* side:{&value.link.origin,&value.link.destination})if(side->state!=transfers::State::removed)
                resolved|=side->endpoint==endpoint || (side->attached_evidence && side->attached_evidence->endpoint==endpoint) || (side->proposed_evidence && side->proposed_evidence->endpoint==endpoint);
            if(!resolved)selected["diagnostic"]=selected.value("diagnostic").toString()+" Choose a destination for this transfer: "+text(allocation.category)+". In Transfers, choose the destination for this split or match an existing transfer.";
        }
        selected["transferEligible"]=pendingRow && !accepted && row.decision.disposition==imports::Disposition::include;
        const bool committed=accepted && row.decision.disposition==imports::Disposition::include && !row.excluded_by_clear;
        selected["committed"]=committed;
        if(committed && repo.committed_changes_supported()) {
            const auto entry=repo.committed_entry({batch,ordinal});selectedCommittedToken=entry.token;selected["draft"]=draft(entry.current.draft,categoryById,dateFormat,amountFormat);
            selected["removed"]=!entry.current.active;selected["canCorrect"]=entry.current.active;
        }
        QVariantList candidates;
        // Committed/discarded rows are read-only and have no duplicate actions.
        if(pendingRow && !committed) for(const auto& id:row.candidates) {
            auto prior=repo.row(id);
            const auto basis=imports::candidate_basis(row.source,prior.source);
            const bool removed=repo.transaction_accepted(id) && !repo.committed_entry(id).current.active;
            const auto basisText=basis?text(imports::basis_label(*basis)):QString("check the imported transaction");
            candidates.push_back(QVariantMap{{"removed",removed},{"batch",text(id.batch)},{"ordinal",static_cast<int>(id.ordinal)},
                {"label",text(id.batch)+" / "+QString::number(id.ordinal+1)+" · "+text(prior.source.format.empty()?"qif":prior.source.format)+" · "+dateText(prior.source.date)+" · "+text(prior.source.payee)+" · "+(prior.source.original_amount?money(*prior.source.original_amount,amountFormat):QString("Unavailable"))+" · "+basisText}});
        }
        for(auto& value:candidates) {auto candidate=value.toMap();if(candidate.value("removed").toBool())candidate["label"]=candidate.value("label").toString()+" · PREVIOUSLY REMOVED — explicit review required";value=candidate;}
        selected["candidates"]=candidates;
        if(row.decision.duplicate_of) {
            selected["duplicate"]=text(row.decision.duplicate_of->batch)+" / "+QString::number(row.decision.duplicate_of->ordinal+1);
            selected["removedDuplicate"]=repo.transaction_accepted(*row.decision.duplicate_of) && !repo.committed_entry(*row.decision.duplicate_of).current.active;
        }
        bool linked=false,endpoint=false,evidence=false,date_locked=false,bank_match=false,live_endpoint=false;
        std::string transfer_id;const imports::Occurrence row_id{batch,ordinal};
        for(const auto& value:transferLinks)for(const auto* side:{&value.link.origin,&value.link.destination}){
            if(side->state==transfers::State::removed)continue;
            const bool hit_endpoint=side->endpoint.entry==row_id;
            const bool hit_evidence=(side->attached_evidence && side->attached_evidence->endpoint.entry==row_id) || (side->proposed_evidence && side->proposed_evidence->endpoint.entry==row_id);
            if(!hit_endpoint && !hit_evidence)continue;
            linked=true;endpoint=endpoint||hit_endpoint;evidence=evidence||hit_evidence;transfer_id=value.link.identity;
            live_endpoint|=hit_endpoint && !value.link.unresolved && !value.link.destination_released;
            date_locked|=hit_evidence || value.link_has_bank_match || !transfers::draft_date_editable(value.link,*side);
            bank_match|=hit_evidence || value.link_has_bank_match || value.link.origin.attached_evidence ||
                value.link.origin.proposed_evidence || value.link.destination.attached_evidence || value.link.destination.proposed_evidence;
        }
        if(linked){
            const bool new_transfer=selected.value("editable").toBool() || (found->state==app::BatchState::protected_drafts && !committed);
            if(new_transfer && !row.excluded_by_clear){
                const bool manual_edit=found->manual && live_endpoint && !evidence;
                selected["manualTransferEditable"]=manual_edit;
                selected["transferDateEditable"]=!manual_edit && endpoint && !date_locked;
                selected["transferDateLocked"]=!manual_edit && bank_match;
            }
            selected["editable"]=false;
            if(!(committed && endpoint && !evidence && !batch.starts_with("~transfer-")))selected["canCorrect"]=false;
            selected["transferId"]=text(transfer_id);
        }
        QVariantList origins;
        for(const auto& value:transferLinks)if(!value.link.unresolved && value.link.origin.state!=transfers::State::removed && value.link.origin.endpoint.account==acct.identity && value.link.origin.endpoint.entry==imports::Occurrence{batch,ordinal})origins.push_back(QVariantMap{{"allocation",text(value.link.origin.endpoint.allocation)},{"link",text(value.link.identity)}});
        selected["transferOrigins"]=origins;
        decorateSelectedTransfers(repo,transferLinks);
        if(row.excluded_by_clear)selected["diagnostic"]="Removed from this account.";
        attachRules(repo,{batch,ordinal},context);
    }
    std::pair<QVariantMap,std::shared_ptr<const app::LedgerView>> snapshot(app::OperationContext* context=nullptr) {
        diag::Span span(diag::Code::snapshot);
        const auto home=QDir::homePath()+"/";const auto full=QFileInfo(path).absoluteFilePath();
        QVariantMap state{{"displayPath",full.startsWith(home)?"~/"+full.mid(home.size()):full},{"active",active},{"path",path},{"canOpen",canOpen},{"unlockRequired",welcomePassword},{"overwriteRequired",overwriteRequired},{"passwordProtected",gateway->password_protected()},{"passwordNotice",passwordNotice}};
        if(!active) {state["bulkReceipt"]=bulkReceipt;state["changeReceipt"]=changeReceipt;state["categoryReceipt"]=categoryReceipt;state["ruleReceipt"]=ruleReceipt;return {state,{}};}
        auto& repo=gateway->repository();restoreAccountSort();catalog();state["dateFormat"]=text(dateFormat);state["amountFormatting"]=amountFormat.enabled;state["amountStyle"]=text(amountFormat.style);state["startupImportCleanup"]=startupCleanupNotice;
        if(metadataSelection!=selected.value("batch").toString()){metadata.clear();metadataSelection=selected.value("batch").toString();}
        diag::cache(diag::Code::metadata,metadata.isEmpty()?diag::EventKind::cache_miss:diag::EventKind::cache_hit);
        if(metadata.isEmpty()) {
            const auto activeAccounts=repo.accounts();
            std::set<std::int64_t> bankMatchOptionalActive;
            for(const auto& account:activeAccounts)
                if(bankMatchOptionalAccounts.contains(account.identity))bankMatchOptionalActive.insert(account.identity);
            state["bankMatchSettingsAvailable"]=!bankMatchSettingsKey.isEmpty();
            if(!totals){
                totals=std::make_shared<LedgerTotals>();
                totals->balances=repo.balances();
                totals->unaccepted=repo.unaccepted_counts();
            }
            std::map<std::int64_t,QVariantMap> accountBalances;
            for(const auto& [id,total]:totals->balances) accountBalances.emplace(id,QVariantMap{{"balance",money(total,amountFormat)}});
            const auto& unacceptedCounts=totals->unaccepted;
            auto packAccount=[&](const app::Account& item){
                const auto found=accountBalances.find(item.identity);
                const auto extra=found==accountBalances.end()?QVariantMap{}:found->second;
                const auto pending=unacceptedCounts.find(item.identity);
                const auto unaccepted=pending==unacceptedCounts.end()?qlonglong{0}:static_cast<qlonglong>(pending->second);
                return QVariantMap{{"id",QString::number(item.identity)},{"name",text(item.name)},{"currency",text(item.currency.code())},{"archived",item.archived},{"balance",extra.value("balance")},{"unaccepted",unaccepted},{"bankMatchOptional",bankMatchOptionalAccounts.contains(item.identity)}};
            };
            QVariantList archivedList;for(const auto& item:repo.archived_accounts()) archivedList.push_back(packAccount(item));
            state["archivedAccounts"]=archivedList;
            const auto acceptance=repo.acceptance_review(bankMatchOptionalActive);QVariantList acceptanceWarnings;bool canOverride=true;
            for(const auto& warning:acceptance.warnings){
                const bool categories=!warning.category_source.empty();
                const bool duplicate=warning.reason=="Review possible duplicates before committing";
                acceptanceWarnings.push_back(QVariantMap{{"account",QString::number(warning.account)},{"batch",text(warning.batch)},{"ordinal",warning.ordinal?static_cast<int>(*warning.ordinal):-1},{"reason",text(warning.reason)},{"overridable",warning.overridable},{"missingDestination",warning.missing_destination},{"categorySource",text(warning.category_source)},
                    {"issueAction",categories?"categories":duplicate?"duplicate":warning.ordinal?"inspect":""},
                    {"actionLabel",categories?"Choose categories…":duplicate?"Review duplicate":warning.ordinal?"Inspect":""}});
                canOverride &= warning.overridable;
            }
            const auto review=deferReview?app::ReviewSheet{}:repo.review_sheet();state["reviewReady"]=!deferReview;QVariantList questions;std::int64_t priorAccount=-1;
            for(const auto& q:review.questions){
                if(bankMatchOptionalActive.contains(q.waiting_account))continue;
                QVariantList rows;
                for(const auto& row:q.rows){auto value=draft(row.draft,categoryById,dateFormat,amountFormat);value["batch"]=text(row.identity.batch);value["ordinal"]=static_cast<int>(row.identity.ordinal);value["account"]=QString::number(row.account);value["accountName"]=text(row.account_name);value["committed"]=row.committed;value["currency"]=text(row.draft.transaction.effective_total().currency().code());value["withdrawal"]=row.draft.transaction.effective_total().units()<0?money(row.draft.transaction.effective_total(),amountFormat):QString();value["deposit"]=row.draft.transaction.effective_total().units()>0?money(row.draft.transaction.effective_total(),amountFormat):QString();value["note"]=text(row.note);value["amountsDiffer"]=false;
                    if(q.kind==app::ReviewKind::link && !q.rows.empty() && row.identity!=q.rows.front().identity && row.draft.transaction.allocations().size()==1 && q.rows.front().draft.transaction.allocations().size()==1) {
                        const auto& left=q.rows.front().draft.transaction.allocations().front().amount;
                        const auto& right=row.draft.transaction.allocations().front().amount;
                        const auto magnitude=[](std::int64_t n)->std::uint64_t{return n<0?std::uint64_t(-(n+1))+1:std::uint64_t(n);};
                        value["amountsDiffer"]=left.currency()==right.currency() && magnitude(left.units())!=magnitude(right.units());
                    }
                    value["sameDate"]=!q.rows.empty() && !row.draft.date.empty() && row.draft.date==q.rows.front().draft.date;value["suggestedLeftAllocation"]=text(row.suggested_left_allocation);value["suggestedRightAllocation"]=text(row.suggested_right_allocation);value["manual"]=row.note=="Manually entered";value["transferLinked"]=row.transfer_linked;value["importOrder"]=QString::number(row.import_order);QVariantList peers;for(const auto& peer:row.duplicate_candidates)peers.push_back(text(peer.batch)+":"+QString::number(peer.ordinal));value["duplicateCandidates"]=peers;value["key"]=text(row.identity.batch)+":"+QString::number(row.identity.ordinal);rows.push_back(value);}
                QString issueAction,actionLabel;
                switch(q.issue_action){
                    case app::ReviewIssueAction::none:break;
                    case app::ReviewIssueAction::inspect:issueAction="inspect";actionLabel="Inspect";break;
                    case app::ReviewIssueAction::repair:issueAction="repair";actionLabel="Repair record";break;
                    case app::ReviewIssueAction::decide_duplicate:issueAction="duplicate";actionLabel="Review duplicate";break;
                    case app::ReviewIssueAction::view_source:issueAction="source";actionLabel="View source";break;
                    case app::ReviewIssueAction::resume:issueAction="resume";actionLabel="Resume import";break;
                    case app::ReviewIssueAction::choose_categories:issueAction="categories";actionLabel="Choose categories…";break;
                }
                const auto kind=q.kind==app::ReviewKind::same?"same":q.kind==app::ReviewKind::link?"link":q.kind==app::ReviewKind::notice?"notice":"correction";
                questions.push_back(QVariantMap{{"waitingLink",text(q.waiting_link)},{"waitingAccount",q.waiting_account?QString::number(q.waiting_account):QString()},{"key",text(q.key)},{"kind",kind},{"account",QString::number(q.account)},{"accountName",text(q.account_name)},{"separator",q.account!=priorAccount},{"reason",text(q.reason)},{"batch",text(q.batch)},{"ordinal",q.ordinal?static_cast<int>(*q.ordinal):-1},{"rows",rows},
                    {"issueAction",issueAction},{"actionLabel",actionLabel},{"revision",QString::number(q.import_revision)},{"categorySource",text(q.category_source)}});priorAccount=q.account;
            }
            QVariantList exclusions;
            for(const auto& rule:repo.link_exclusions())if(!rule.removed)exclusions.push_back(QVariantMap{{"identity",text(rule.identity)},{"field",text(rule.field)},{"expression",text(rule.expression)},{"account",QString::number(rule.account)},{"regex",rule.regex}});
            state["linkExclusions"]=exclusions;state["linkExclusionPreview"]=linkExclusionPreview;
            state["reviewQuestions"]=questions;state["reviewCount"]=questions.size();state["reviewGeneration"]=QString::number(review.generation);state["canUndoReview"]=review.can_undo;state["canUndoTransferAssignment"]=repo.can_undo_transfer_assignment();state["reviewLinkPreview"]=reviewLinkPreview;
            publishLedgerAttention(repo,review,state);
            QVariantList undoableImports;
            for(const auto& item:repo.undoable_imports()) {
                QVariantList accounts;for(const auto id:item.accounts)accounts.push_back(QString::number(id));
                const auto dates=item.first_date.empty()?QString("No transaction dates"):dateText(item.first_date)+(item.last_date!=item.first_date?QString(" – ")+dateText(item.last_date):QString());
                const auto label=QString("%1 import · %2 · Records: %3").arg(text(item.format).toUpper(),dates).arg(item.records);
                undoableImports.push_back(QVariantMap{{"source",text(item.source)},{"label",label},{"accounts",accounts}});
            }
            state["undoableImports"]=undoableImports;
            const auto rollback=repo.rollback_review();QVariantList affected;for(const auto id:rollback.affected_accounts)affected.push_back(QString::number(id));
            state["rollback"]=QVariantMap{{"token",QString::number(rollback.token)},{"transactions",static_cast<qlonglong>(rollback.transactions)},{"failures",static_cast<qlonglong>(rollback.failures)},{"accounts",affected}};
            state["newTransactions"]=static_cast<qlonglong>(acceptance.transactions);state["importFailures"]=static_cast<qlonglong>(acceptance.failed_records);state["acceptanceWarnings"]=acceptanceWarnings;state["canIgnoreWarnings"]=canOverride;
            state["committedChangesSupported"]=repo.committed_changes_supported();state["categoriesSupported"]=repo.categories_supported();
            if(!repo.account_selected()) {
                cachedAccount.reset();
                const auto archivedHome=archivedList.isEmpty()?QString():archivedList.front().toMap().value("currency").toString();
                state["accounts"]=QVariantList{};state["accountSelected"]=false;state["readOnly"]=true;state["archived"]=false;
                state["emptyActive"]="No active account is selected. Archived accounts remain available.";
                state["homeCurrency"]=archivedHome;state["accountId"]="";state["name"]="";state["currency"]=archivedHome;
                state["openingDate"]="";state["opening"]="";state["frozen"]=false;state["confirmed"]=false;
                state["committed"]="";state["projectionAvailable"]=false;state["projected"]="Incomplete — review import";
                state["batches"]=QVariantList{};state["undoableAccountOperation"]="";state["currencyWarning"]=false;
                state["transfersSupported"]=repo.transfers_supported();state["nextAccountId"]=QString::number(repo.next_account_identity());
                metadata=state;
            } else {
            cachedAccount=repo.account();const auto& acct=*cachedAccount;
            state["accountSelected"]=true;state["archived"]=acct.archived;state["readOnly"]=acct.archived;state["emptyActive"]="";
            state["currencyWarning"]=repo.account_currency_warning();
            const auto undoable=repo.undoable_account_operation();state["undoableAccountOperation"]=undoable?text(*undoable):QString();
            state["accountId"]=QString::number(acct.identity);
            QVariantList accountList;
            for(const auto& item:activeAccounts) accountList.push_back(packAccount(item));
            state["accounts"]=accountList;state["homeCurrency"]=accountList.isEmpty()?text(acct.currency.code()):accountList.front().toMap().value("currency");
            state["transfersSupported"]=repo.transfers_supported();
            if(repo.transfers_supported()){
                state["transferSequence"]=QString::number(repo.transfer_sequence());QVariantList items;QVariantMap navigation;
                for(const auto& value:repo.transfers()){
                    const auto& side=value.link.origin.endpoint.account==acct.identity?value.link.origin:value.link.destination;
                    const auto& other=value.link.origin.endpoint.account==acct.identity?value.link.destination:value.link.origin;
                    if(side.state==transfers::State::removed)continue;
                    if(transfers::protected_draft(value.link,acct.identity))state["pendingProtected"]=true;
                    const auto target=other.attached_evidence?other.attached_evidence->endpoint:other.endpoint;
                    QString otherName;const auto otherId=QString::number(other.endpoint.account);
                    for(const auto& item:accountList)if(item.toMap().value("id").toString()==otherId)otherName=item.toMap().value("name").toString();
                    if(otherName.isEmpty())for(const auto& item:archivedList)if(item.toMap().value("id").toString()==otherId)otherName=item.toMap().value("name").toString();
                    if(side.endpoint.account==acct.identity && !value.link.unresolved && !value.link.destination_released && other.state!=transfers::State::removed) {
                        const QVariantMap destination{{"counterpartAccount",QString::number(target.account)},
                            {"counterpartBatch",text(target.entry.batch)},{"counterpartOrdinal",static_cast<int>(target.entry.ordinal)},
                            {"arrow",side.amount.units()<0?"←":side.amount.units()>0?"→":"↔"},
                            {"description",(side.amount.units()<0?QString("Transfer to "):side.amount.units()>0?QString("Transfer from "):QString("Transfer with "))+otherName+" — show matching transaction"}};
                        const auto addEndpoint=[&](const transfers::Endpoint& endpoint){
                            const auto key=text(endpoint.entry.batch)+":"+QString::number(endpoint.entry.ordinal);
                            auto splits=navigation.value(key).toMap();splits[text(endpoint.allocation)]=destination;navigation[key]=splits;
                        };
                        addEndpoint(side.endpoint);
                        if(side.attached_evidence)addEndpoint(side.attached_evidence->endpoint);
                    }
                    items.push_back(QVariantMap{{"id",text(value.link.identity)},{"label",otherName+" · "+money(side.amount,amountFormat)+" · "+dateText(side.date)},{"amount",money(side.amount,amountFormat)},{"date",dateText(side.date)},{"committed",side.state==transfers::State::committed},{"accepted",side.accepted_unmatched},{"evidenced",side.independent_evidence || value.source_matched},{"proposed",side.proposed_evidence.has_value()},{"provisional",side.provisional_date},{"protected",transfers::protected_draft(value.link,acct.identity)},{"local",!side.ledger_entry && !side.attached_evidence && (side.manually_entered || !side.independent_evidence)},{"isOrigin",value.link.origin.endpoint.account==acct.identity},{"counterpartAccount",QString::number(target.account)},{"counterpartBatch",text(target.entry.batch)},{"counterpartOrdinal",static_cast<int>(target.entry.ordinal)}});
                }state["transfers"]=items;state["transferNavigation"]=navigation;
                if(reportLedgerActive){
                    AccountRestore navigationAccounts(repo);
                    std::set<std::int64_t> shown;for(const auto& [id,account]:reportMembers)shown.insert(account);
                    for(auto account:shown)if(account!=acct.identity){
                        navigationAccounts.select(account);
                        for(const auto& value:repo.transfers()){
                            const auto& side=value.link.origin.endpoint.account==account?value.link.origin:value.link.destination;
                            const auto& other=value.link.origin.endpoint.account==account?value.link.destination:value.link.origin;
                            if(side.state==transfers::State::removed || side.endpoint.account!=account || value.link.unresolved || value.link.destination_released || other.state==transfers::State::removed)continue;
                            const auto target=other.attached_evidence?other.attached_evidence->endpoint:other.endpoint;
                            QString otherName;const auto otherId=QString::number(other.endpoint.account);
                            for(const auto& item:accountList)if(item.toMap().value("id").toString()==otherId)otherName=item.toMap().value("name").toString();
                            if(otherName.isEmpty())for(const auto& item:archivedList)if(item.toMap().value("id").toString()==otherId)otherName=item.toMap().value("name").toString();
                            const QVariantMap destination{{"counterpartAccount",QString::number(target.account)},
                                {"counterpartBatch",text(target.entry.batch)},{"counterpartOrdinal",static_cast<int>(target.entry.ordinal)},
                                {"arrow",side.amount.units()<0?"←":side.amount.units()>0?"→":"↔"},
                                {"description",(side.amount.units()<0?QString("Transfer to "):side.amount.units()>0?QString("Transfer from "):QString("Transfer with "))+otherName+" — show matching transaction"}};
                            const auto addEndpoint=[&](const transfers::Endpoint& endpoint){
                                const auto key=text(endpoint.entry.batch)+":"+QString::number(endpoint.entry.ordinal);
                                auto splits=navigation.value(key).toMap();splits[text(endpoint.allocation)]=destination;navigation[key]=splits;
                            };
                            addEndpoint(side.endpoint);if(side.attached_evidence)addEndpoint(side.attached_evidence->endpoint);
                        }
                    }
                    state["transferNavigation"]=navigation;
                }
                QVariantList journal;
                for(const auto& entry:repo.transfer_journal()){
                    const auto accountName=[&](std::int64_t id){
                        for(const auto& list:{accountList,archivedList})for(const auto& item:list)if(item.toMap().value("id").toString()==QString::number(id))return item.toMap().value("name").toString();
                        return QString("Deleted account");
                    };
                    auto actionLabel=text(entry.action);actionLabel.replace('_',' ');
                    const auto line=actionLabel+" · "+accountName(entry.origin_account)+" "+money(entry.origin_amount,amountFormat)+" "+dateText(entry.origin_date)+" → "+accountName(entry.destination_account)+" "+money(entry.destination_amount,amountFormat)+" "+dateText(entry.destination_date)+(entry.unresolved?" · unresolved":"");
                    journal.push_back(QVariantMap{{"operation",text(entry.operation)},{"action",text(entry.action)},{"link",text(entry.link)},{"sequence",QString::number(entry.sequence)},{"originAccount",QString::number(entry.origin_account)},{"destinationAccount",QString::number(entry.destination_account)},{"originAmount",money(entry.origin_amount,amountFormat)},{"destinationAmount",money(entry.destination_amount,amountFormat)},{"originDate",dateText(entry.origin_date)},{"destinationDate",dateText(entry.destination_date)},{"unresolved",entry.unresolved},{"text",line}});
                }
                state["transferJournal"]=journal;
            }
            state["nextAccountId"]=QString::number(repo.next_account_identity());
            state["name"]=text(acct.name); state["currency"]=text(acct.currency.code()); state["currencyDefinition"]=text(acct.currency.definition_id());
            state["openingDate"]=dateText(acct.opening_date); state["opening"]=money(acct.opening,amountFormat);
            state["frozen"]=acct.frozen; state["confirmed"]=acct.opening_confirmed;
            if(!totals->committed || totals->account!=acct.identity){
                totals->account=acct.identity;
                totals->committed=repo.committed_balance();
                totals->projected=repo.projected_balance();
            }
            state["balance"]=accountBalances.contains(acct.identity)?accountBalances.at(acct.identity).value("balance"):QVariant(money(repo.balance(),amountFormat));
            state["committed"]=money(*totals->committed,amountFormat);
            const auto& projection=totals->projected;
            state["projectionAvailable"]=projection.has_value(); state["projected"]=projection?money(*projection,amountFormat):"Incomplete — review import";
            QVariantList batches;QVariantMap manualBatches;
            for(const auto& b:repo.batches()) {
                if(b.manual){manualBatches[text(b.id)]=true;continue;}
                QVariantMap info{{"id",text(b.id)},{"count",static_cast<int>(b.count)},{"status",b.state==app::BatchState::pending?"Draft":b.state==app::BatchState::committed?"Committed":b.state==app::BatchState::captured?"Processing incomplete":b.state==app::BatchState::protected_drafts?"Protected drafts":"Discarded"},{"blocked",b.blocked},{"processingIncomplete",b.processing_incomplete},{"revision",static_cast<qlonglong>(b.revision)}};
                if(b.processing_incomplete) info["diagnostics"]="Import unfinished. Resume or discard this import.";
                else if(b.blocked) {
                    const auto parsed=repo.parsed_source(b.id);
                    const auto sourceBytes=repo.evidence(b.id);
                    QStringList diagnostics;
                    if(parsed.diagnostic) diagnostics<<text(qif::message(parsed.diagnostic->issue))+" at byte "+QString::number(parsed.diagnostic->offset);
                    for(std::size_t i=0;i<parsed.records.size() && diagnostics.size()<100;++i) if(parsed.records[i].diagnostic)
                        diagnostics<<text(qif::describe_record(sourceBytes,parsed.records[i],i));
                    info["diagnostics"]=diagnostics.join('\n');
                }
                if(b.state==app::BatchState::pending || b.state==app::BatchState::captured){const auto progress=repo.repair_progress(b.id);info["repairs"]=static_cast<int>(progress.total);info["repairsDone"]=static_cast<int>(progress.done);info["amountRepairs"]=static_cast<int>(progress.amounts);info["unsupported"]=static_cast<int>(progress.blocked);}
                info["completed"]=b.completed;
                auto [outcome,inserted]=totals->imports.try_emplace(b.id);
                if(inserted)outcome->second=repo.import_result(b.id);
                const auto& result=outcome->second;
                info["outcome"]=QString("Selected import: %1 added; %2 already present; %3 failed").arg(result.added).arg(result.already_present).arg(result.failed);
                if(b.completed)info["status"]="Complete";
                batches.push_back(info);
                if(!state.contains("importOutcome") || state.value("importOutcomeBatch").toString()!=selected.value("batch").toString() || b.id==str(selected.value("batch"))){state["importOutcomeBatch"]=text(b.id);state["importOutcome"]=info.value("outcome");}
                if(((b.state==app::BatchState::pending && !b.completed) || b.state==app::BatchState::captured) && (!state.contains("pending") || state.value("pending").toMap().value("id").toString()!=selected.value("batch").toString() || b.id==str(selected.value("batch")))) state["pending"]=info;
                if(b.state==app::BatchState::protected_drafts){std::vector<Money> values;for(std::size_t n=0;n<b.count;++n){const auto r=repo.row({b.id,n});if(!r.excluded_by_clear && r.draft && r.decision.disposition==imports::Disposition::include)values.push_back(r.draft->transaction.effective_total());}const auto change=imports::sum(acct.currency,values);info["change"]=money(change,amountFormat);info["after"]=money(repo.committed_balance()+change,amountFormat);auto retained=state.value("protectedImports").toList();retained.push_back(info);state["protectedImports"]=retained;}
            }
            state["batches"]=batches;state["manualBatches"]=manualBatches;
            QVariantList categoryDecisions;
            for(const auto& pending:repo.missing_import_categories()) {
                QVariantList names;for(const auto& name:pending.names)names.push_back(text(name));
                categoryDecisions.push_back(QVariantMap{{"source",text(pending.source)},{"names",names}});
            }
            state["importCategoryDecisions"]=categoryDecisions;
            for(const auto& group:repo.import_groups())if(group.state!=app::GroupState::aborted) {
                const auto member=std::find_if(group.accounts.begin(),group.accounts.end(),[&](const auto& value){return value.account==acct.identity;});
                if(member==group.accounts.end())continue;
                const auto own=std::find_if(batches.begin(),batches.end(),[&](const auto& v){return str(v.toMap().value("id"))==member->batch;});
                if(own==batches.end() || own->toMap().value("completed").toBool() || (state.contains("pending") && own->toMap().value("id")!=state.value("pending").toMap().value("id")) || own->toMap().value("status")=="Discarded" || own->toMap().value("status")=="Committed")continue;
                const auto document=statements::inspect(repo.evidence(member->batch),"");
                QVariantList importedCategories;const auto accountAliases=repo.account_aliases();
                for(const auto& c:document.categories)importedCategories.push_back(QVariantMap{{"name",text(c.name)},{"description",text(c.description)},{"type",c.type=='I'?"Income":c.type=='E'?"Expense":"Unspecified"},{"warning",std::any_of(accountAliases.begin(),accountAliases.end(),[&](const auto& alias){return app::account_name_matches(alias.name,c.name);})?"Import warning: existing account or alias; no ordinary category will be created":""},{"taxSchedule",text(c.tax_schedule)},{"budget",text(c.budget)},{"taxRelated",c.tax_related}});
                QVariantList blockers;
                const auto groupAccounts=repo.accounts();
                const auto accountName=[&](std::int64_t id){const auto account=std::find_if(groupAccounts.begin(),groupAccounts.end(),[&](const auto& a){return a.identity==id;});return account==groupAccounts.end()?QString::number(id):text(account->name);};
                for(const auto& item:group.blockers){
                    QVariantList candidates;
                    for(const auto& candidate:item.candidates)candidates.push_back(QVariantMap{{"account",QString::number(candidate.account)},{"name",accountName(candidate.account)},{"batch",text(candidate.batch)},{"record",static_cast<int>(candidate.ordinal)},{"allocation",text(candidate.allocation)},{"date",dateText(candidate.date)},{"amount",money(candidate.amount,amountFormat)},{"currency",text(candidate.amount.currency().code())},{"status",text(candidate.status)}});
                    blockers.push_back(QVariantMap{{"account",QString::number(item.account)},{"name",accountName(item.account)},{"batch",text(item.batch)},{"record",item.ordinal?static_cast<int>(*item.ordinal):-1},{"reason",text(item.reason)},{"allocation",text(item.allocation)},{"candidates",candidates},{"candidateCount",static_cast<int>(item.candidate_count)}});
                }
                state["importGroup"]=QVariantMap{{"id",text(group.id)},{"started",group.state==app::GroupState::started},{"blockers",blockers},{"unresolvedTransfers",static_cast<int>(group.unresolved_transfers)},{"ready",group.unresolved==0},{"repairs",static_cast<int>(group.repairs_total)},{"done",static_cast<int>(group.repairs_done)},{"amountRepairs",static_cast<int>(group.amount_repairs)},{"blocked",static_cast<int>(group.blocked_records)},{"unresolved",static_cast<int>(group.unresolved)},{"sourceAccount",static_cast<int>(member->source_account)},{"categories",importedCategories}};
                state["groupOpeningFixed"]=member->created && static_cast<int>(member->balance_choice)>=5;
                state["groupOpeningReady"]=member->created && member->balance_choice!=app::ReportedBalanceChoice::unreviewed;
                state["groupReviewedChange"]=member->reviewed_change?money(*member->reviewed_change,amountFormat):QString("Incomplete");
                state["groupReportedBalance"]=document.accounts[member->source_account].reported_balance?text(*document.accounts[member->source_account].reported_balance):QString("Not supplied");
                state["groupProposedOpening"]=member->proposed_opening?money(*member->proposed_opening,amountFormat):QString("Not confirmed");
            }

            state["receipt"]=receipt;
            metadata=state;
            }
        } else state=metadata;
        if(reportLedgerActive && !cachedView)buildReportLedger(context);
        if(!reportsLoaded)loadReports();
        state["exchangePreview"]=exchangePreview;state["qifExportAccounts"]=qifExportAccounts;state["exchangeMessage"]=exchangeMessage;state["actionPreparing"]=repo.action_preparing();
        state["reportPdf"]=reportPdfState;state["reports"]=reportDefinitions;state["reportRevision"]=QString::number(reportCatalog.revision);state["reportResult"]=reportResult;state["reportDetails"]=reportDetails;state["reportLedgerActive"]=reportLedgerActive;state["reportRowInfo"]=reportRowInfo;
        state["autoMerge"]=automaticReviewPreference("AutoMerge");
        state["autoLink"]=automaticReviewPreference("AutoLink");
        state["sidebarAccounts"]=sidebarAccounts(state.value("accounts").toList(),sortDocument+"/SidebarOrder");
        QVariantMap actionUndo;
        if(const auto head=repo.action_head();head && !repo.action_preparing()) {
                const auto token=repo.action_token();if(!cachedUndo || cachedUndo->token!=token){cachedUndo=repo.preview_undo(head->id,token);cachedUndoLabel=text(repo.action_display_label(*head));cachedUndoChange=historyConfirmChange(repo.action_field_changes(*head));}
                const auto& preview=*cachedUndo;QStringList names;QVariantList accountList;
                const auto accounts=repo.accounts();for(const auto id:preview.accounts){const auto found=std::find_if(accounts.begin(),accounts.end(),[&](const auto& value){return value.identity==id;});if(found!=accounts.end()){names.push_back(text(found->name));accountList.push_back(text(found->name));}}
                actionUndo={{"id",text(head->id)},{"session",QString::number(preview.token.session)},{"epoch",QString::number(preview.token.epoch)},{"label",cachedUndoLabel},{"change",cachedUndoChange},{"count",static_cast<qlonglong>(preview.action.count)},{"accounts",names.join(", ")},{"accountList",accountList},{"kind",static_cast<int>(head->kind)},{"refusal",text(preview.refusal)}};
        }
        state["actionUndo"]=actionUndo;state["canUndoAction"]=!actionUndo.isEmpty() && actionUndo.value("refusal").toString().isEmpty();
        QVariantMap actionRedo;QVariantList redoHistory;
        const auto redo=repo.redo_history();const auto redoToken=repo.action_token();
        for(const auto& item:redo)redoHistory.push_back(QVariantMap{{"id",text(item.id)},{"label",text(item.label)},{"count",static_cast<qlonglong>(item.count)}});
        if(!redo.empty() && !repo.action_preparing())actionRedo={{"id",text(redo.front().id)},{"head",text(redoToken.head)},{"session",QString::number(redoToken.session)},{"epoch",QString::number(redoToken.epoch)},{"label",text(redo.front().label)}};
        state["actionRedo"]=actionRedo;state["canRedoAction"]=!actionRedo.isEmpty();state["redoHistory"]=redoHistory;
        state["canUndoManual"]=false;state["canUndoEdit"]=state["canUndoAction"];state["groupEditUndo"]=false;
        state["editUndoLabel"]=actionUndo.isEmpty()?QString("Undo"):QString("Undo %1…").arg(actionUndo.value("label").toString());state["ledgerEditGeneration"]=QString::number(repo.ledger_edit_generation());
        state["importUndoPreview"]=importUndoPreview;
        state["reviewFeedback"]=reviewFeedback;state["importFeedback"]=importFeedback;state["importDestination"]=importDestination;state["importPlan"]=importPlan;state["importDateQuestion"]=importDateQuestion;
        QVariantList aliasList;for(const auto& alias:repo.account_aliases())aliasList.push_back(QVariantMap{{"name",text(alias.name)},{"accountId",QString::number(alias.account)}});
        state["accountAliases"]=aliasList;
        state["accountCategories"]=categoryById.value("@accounts");
        state["categories"]=categories;state["categoryById"]=categoryById;state["catalogRevision"]=QString::number(catalogRevision);
        state["accountDeletionClearsHistory"]=accountDeletionClears;state["categorySelected"]=categorySelected;state["categoryHistory"]=categoryHistory;state["categoryPreview"]=categoryPreview;state["categoryReceipt"]=categoryReceipt;
        if(repo.rules_supported() && !rulesLoaded) loadRules();
        state["rulesSupported"]=repo.rules_supported();state["rules"]=rules;state["ruleTombstones"]=ruleTombstones;state["ruleRevision"]=QString::number(ruleRevision);
        state["ruleLimit"]=static_cast<int>(rules::EvaluationLimits::rules);
        state["canUndoRules"]=repo.can_undo_account_rules();state["rulePreview"]=rulePreview;state["ruleReceipt"]=ruleReceipt;state["rulePrefill"]=rulePrefill;
        state["selected"]=selected;state["reviewSource"]=reviewSource;state["changePreview"]=changePreview;state["changeReceipt"]=changeReceipt;
        state["deletionPreview"]=deletionPreview;state["bulkSupported"]=repo.bulk_supported();state["bulkPreview"]=bulkPreview;state["bulkReceipt"]=bulkReceipt;
        state["reapplyPreview"]=reapplyPreview;state["reapplyReceipt"]=reapplyReceipt;
        state["history"]=history;state["entryHistory"]=entryHistory;state["historyTitle"]=historyTitle;state["historyMore"]=historyMore;state["historyCursor"]=historyCursor;state["historyFocus"]=historyFocus;state["historyFocusBatch"]=historyFocusBatch;state["historyFocusOrdinal"]=historyFocusOrdinal;state["historyNotice"]=historyNotice;
        state["mode"]=projected?"Projected":"Committed";state["sort"]=sort;state["descending"]=descending;
        state["selectedIndex"]=-1;
        // Failed records stay in import review; valid saved rows remain visible.
        if(!repo.account_selected()) return {state,{}};
        diag::cache(diag::Code::search,cachedView?diag::EventKind::cache_hit:diag::EventKind::cache_miss);
        if(!cachedView) {
            diag::Span searchSpan(diag::Code::search);
            diag::cache(diag::Code::ledger,cachedLedger?diag::EventKind::cache_hit:diag::EventKind::cache_miss);
            if(!cachedLedger) {
                diag::Span ledgerSpan(diag::Code::ledger);
                cachedLedger=std::make_shared<std::vector<app::LedgerRow>>(repo.current_ledger());
                if(newManual)cachedLedger->push_back({{newManualId,0},INT64_MAX,*newManual,false});
                // A presentation-only copy resolves current names for both visible
                // rows and literal filtering. Stored interpretations remain intact.
                const auto transferCategories=transferCategoryLabels(repo);
                const auto ledgerAccount=repo.account().identity;
                // Category labels depend on the name/binding and this catalog,
                // not on the allocation's memo, amount or provenance. Build the
                // editor map once per distinct label instead of once per row.
                std::map<std::pair<std::string,std::string>,std::string> labels;
                if(repo.categories_supported())for(auto& row:*cachedLedger) {
                    auto values=row.draft.transaction.allocations();
                    for(auto& value:values){
                        const auto transfer=transferCategories.find({ledgerAccount,row.identity,value.identity});
                        if(transfer!=transferCategories.end())value.category=transfer->second;
                        else {
                            const auto key=std::make_pair(value.category,value.category_binding?value.category_binding->identity:std::string{});
                            auto found=labels.find(key);
                            if(found==labels.end())found=labels.emplace(key,allocationMap(value,categoryById,amountFormat).value("categoryDisplay").toString().toStdString()).first;
                            value.category=found->second;
                        }
                    }
                    row.draft.transaction=row.draft.transaction.corrected(row.draft.transaction.effective_total(),std::move(values));
                }
            }
            app::LedgerSearch query(filter.toStdString(),QDate::currentDate().year(),dateFormat);
            struct SourceFile {std::string bytes;std::vector<std::pair<std::size_t,std::size_t>> spans;};
            std::map<std::string,SourceFile> sources;std::size_t sourceBytes=0;
            const auto lookup=[&](const imports::Occurrence& ledgerId)->std::optional<std::string_view>{
                if(ledgerId.batch.starts_with("~transfer-") || ledgerId.batch==newManualId)return {};
                const auto original=repo.imported_original(ledgerId);if(!original)return {};const auto& id=*original;
                auto found=sources.find(id.batch);
                if(found==sources.end()){
                    if(context)context->checkpoint("Searching imported transactions");
                    SourceFile file;file.bytes=repo.evidence(id.batch);
                    if(file.bytes.size()>256*1024*1024-sourceBytes)throw std::runtime_error("Search source budget exceeds 256 MiB");
                    sourceBytes+=file.bytes.size();
                    const auto batches=repo.batches();const auto batch=std::find_if(batches.begin(),batches.end(),[&](const auto& b){return b.id==id.batch;});
                    if(batch==batches.end())throw std::runtime_error("Search source batch is unavailable");
                    const auto parsed=repo.parsed_source(batch->id,[&]{if(context)context->checkpoint();});
                    if(!parsed.admissible || parsed.records.size()!=batch->count)throw std::runtime_error("The imported file could not be read completely for search");
                    for(const auto& record:parsed.records)file.spans.emplace_back(record.begin,record.end);
                    found=sources.emplace(id.batch,std::move(file)).first;
                }
                if(id.ordinal>=found->second.spans.size())throw std::runtime_error("Search source occurrence is unavailable");
                const auto [begin,end]=found->second.spans[id.ordinal];
                return std::string_view(found->second.bytes).substr(begin,end-begin);
            };
            auto view=app::search_ledger(*cachedAccount,*cachedLedger,query,sort,descending,lookup,[&]{return context && context->state.load()==app::OperationContext::requested;});
            if(newManual || revealManual){
                const auto id=newManual?imports::Occurrence{newManualId,0}:*revealManual;
                const auto complete=app::ledger_view(*cachedAccount,*cachedLedger,"",sort,descending);
                for(const auto index:complete.order)if(view.rows[index].identity==id && std::find(view.order.begin(),view.order.end(),index)==view.order.end()) {
                    const auto rank=std::find(complete.order.begin(),complete.order.end(),index);
                    auto where=std::find_if(view.order.begin(),view.order.end(),[&](auto other){return std::find(complete.order.begin(),complete.order.end(),other)>rank;});
                    view.order.insert(where,index);
                    const auto amount=view.rows[index].draft.transaction.effective_total();
                    if(amount.units()<0)view.withdrawals=view.withdrawals+amount;else view.deposits=view.deposits+amount;
                    break;
                }
            }
            cachedView=std::make_shared<const app::LedgerView>(std::move(view));
        }
        state["withdrawals"]=money(cachedView->withdrawals,amountFormat);state["deposits"]=money(cachedView->deposits,amountFormat);
        if(selected.contains("ordinal")) {
            for(std::size_t position=0;position<cachedView->order.size();++position) {
                const auto& id=cachedView->rows[cachedView->order[position]].identity;
                if(id.batch==selectedBatch && id.ordinal==selectedOrdinal) {state["selectedIndex"]=static_cast<int>(position);break;}
            }
        }
        std::set<imports::Occurrence> retained;
        std::map<imports::Occurrence,QString> duplicateKeys;
        if(!reportLedgerActive)for(const auto& questionValue:state.value("reviewQuestions").toList()){
            const auto question=questionValue.toMap();
            if(question.value("kind")!="same" || question.value("account")!=state.value("accountId"))continue;
            for(const auto& rowValue:question.value("rows").toList()){
                const auto row=rowValue.toMap();
                duplicateKeys.emplace(imports::Occurrence{str(row.value("batch")),row.value("ordinal").toULongLong()},row.value("key").toString());
            }
        }
        QVariantMap duplicateBalances;
        // The view stores every posting's balance even when a filter hides the row.
        for(std::size_t i=0;i<cachedView->rows.size();++i){
            const auto& id=cachedView->rows[i].identity;
            if(selection.contains(id))retained.insert(id);
            if(const auto key=duplicateKeys.find(id);key!=duplicateKeys.end())
                duplicateBalances.insert(key->second,money(cachedView->balances[i],amountFormat));
        }
        state["duplicateBalances"]=duplicateBalances;
        selection=std::move(retained);
        cachedLinkedRows.clear();
        if(repo.transfers_supported())for(const auto& value:repo.transfers())if(!value.link.unresolved && value.link.origin.state!=transfers::State::removed){cachedLinkedRows.insert(value.link.origin.endpoint.entry);if(value.link.destination.state!=transfers::State::removed)cachedLinkedRows.insert(value.link.destination.endpoint.entry);}
        QVariantList selectedIds;QVariantMap selectedKeys;
        for(const auto& id:selection){QVariantMap value{{"batch",text(id.batch)},{"ordinal",static_cast<int>(id.ordinal)}};for(const auto& row:cachedView->rows)if(row.identity==id){value=draft(row.draft,categoryById,dateFormat,amountFormat);value["batch"]=text(id.batch);value["ordinal"]=static_cast<int>(id.ordinal);value["committed"]=row.committed;break;}value["manual"]=state.value("manualBatches").toMap().contains(text(id.batch));value["transferLinked"]=cachedLinkedRows.contains(id);selectedIds.push_back(value);selectedKeys[text(id.batch)+":"+QString::number(id.ordinal)]=true;}
        state["filter"]=filter;state["transferReceipt"]=transferReceipt;state["transferCandidates"]=transferCandidates;state["candidateLink"]=candidateLink;state["transferMergePreview"]=transferMergePreview;
        if(pendingManualTransferEdit)state["manualTransferConfirmation"]=text(pendingManualTransferEdit->confirmation);
        state["selection"]=selectedIds;state["selectionKeys"]=selectedKeys;state["selectionCount"]=static_cast<int>(selection.size());
        const auto selected_rows=std::vector<imports::Occurrence>(selection.begin(),selection.end());
        const auto unmerge=repo.preview_unmerge(selected_rows);
        state["canUnmerge"]=unmerge.available;
        state["unmergeNotice"]=text(unmerge.notice);
        int focus=-1;
        if(selectionFocus)for(std::size_t i=0;i<cachedView->order.size();++i)if(cachedView->rows[cachedView->order[i]].identity==*selectionFocus){focus=static_cast<int>(i);break;}
        state["selectionIndex"]=focus;state["selectionFocusKey"]=selectionFocus?text(selectionFocus->batch)+":"+QString::number(selectionFocus->ordinal):QString();
        return {state,cachedView};
    }
    void publishPreview(const app::RulePreviewResult& result,bool single) {
        QVariantList records;
        for(const auto& match:result.matches)records.push_back(QVariantMap{
            {"batch",text(match.identity.batch)},{"ordinal",static_cast<int>(match.identity.ordinal)},
            {"date",dateText(match.date)},{"payee",text(match.payee)},{"account",text(match.account)},{"amount",money(match.amount,amountFormat)}});
        const auto count=result.matches.size();
        rulePreview={{"label",single?QString("This rule · current account"):result.unsaved_rules?QString("Unsaved rules"):QString("Saved rules")},
            {"unsaved",result.unsaved_rules},{"single",single},{"batch",text(result.batch)},{"batchRevision",QString::number(result.batch_revision)},
            {"rulesetRevision",QString::number(result.ruleset_revision)},{"catalogRevision",QString::number(result.catalog_revision)},{"replaceManual",result.replace_manual},
            {"operation",result.unsaved_rules?QString():text(ruleApplyOperation)},{"evaluated",static_cast<int>(result.evaluated)},{"changed",static_cast<int>(result.changed)},
            {"matched",static_cast<int>(count)},{"records",records},
            {"summaryText",QString("%1 transactions match. %2 already categorized. %3 handled by earlier rules. %4 eligible; %5 will change.").arg(result.raw_matches).arg(result.categorized_matches).arg(result.earlier_matches).arg(result.eligible_matches).arg(result.changed)}};
    }
    void execute(const QString& action,const QVariantMap& input, app::OperationContext& context) {
        ledgerUpdate.reset();
        diagnosticSaved=false;diagnosticUnchanged=false;diagnosticPresentationFailed=false;passwordNotice.clear();
        reviewSource.clear();
        auto a=input;
        if(action!="save" || !a.value("confirmManualTransfer").toBool())pendingManualTransferEdit.reset();
        if(active && a.contains("date"))a["date"]=text(parse_display_date(str(a.value("date")),dateFormat));
        if(active && action=="map_import") {
            auto mappings=a.value("mappings").toList();
            for(auto& item:mappings){auto mapping=item.toMap();if(mapping.value("create").toBool())mapping["date"]=text(parse_display_date(str(mapping.value("date")),dateFormat));item=mapping;}
            a["mappings"]=mappings;
        }
        context.checkpoint();
        overwriteRequired=false;
        if(action=="prepare_create") {
            if(active) throw std::logic_error("Close the current dataset first");
            path=a.value("path").toString();canOpen=false;welcomePassword=false;return;
        }
        if(action=="probe") {
            if(active) throw std::logic_error("Close the current dataset first");
            path=a.value("path").toString();canOpen=false;welcomePassword=false;
            if(!QFileInfo(path).isFile()) throw std::runtime_error("Dataset file not found or inaccessible");
            try {gateway->probe(path.toStdString(),context);canOpen=true;}
            catch(const app::UnlockRequired&) {welcomePassword=true;}
            return;
        }
        // Income grouping changes no ledger values, labels, filters or Review facts.
        const bool incomeOnly=action=="apply_category" &&
            (a.contains("income") || (preparedCategory && preparedCategory->request.action==app::CategoryAction::set_income));
        const bool definitionOnly=action=="rules_save" && !a.value("apply").toBool();
        if(definitionOnly){metadata.clear();rulesLoaded=false;}
        if(!incomeOnly && !definitionOnly && !action.startsWith("exchange_") && !action.startsWith("report_") && action!="select" && action!="query" && action!="inspect" && action!="evidence" && action!="history" && action!="entry_history" && action!="preview_change" && action!="cancel_change" && action!="cancel_merge" && action!="cancel_reapply" && action!="category_select" && action!="preview_category" && action!="cancel_category_preview" && action!="rules_load" && action!="rules_discard" && action!="rules_preview" && action!="rules_prefill" && action!="date_format") {if(action!="select_account")deferReview=false;invalidate();}
        if(action=="close" || action=="open" || action=="unlock" || action=="create"){exchangeDocument={};exchangePreview.clear();qifExportAccounts.clear();exchangeMessage.clear();reportLedgerActive=false;reportMembers.clear();reportRowInfo.clear();reportsLoaded=false;reportCatalog={};reportDefinitions.clear();reportPdf.reset();reportPdfState.clear();reportSnapshot.reset();reportResult.clear();reportDetails.clear();importUndoPreview.clear();importDestination=false;importFeedback.clear();dateImport.reset();importDateQuestion.clear();preparedImport.reset();preparedMappings.reset();importMappingArgs.clear();importPlan.clear();accountViews.clear();transferReceipt.clear();transferCandidates.clear();candidateLink.clear();transferMergePreview.clear();preparedMerge.reset();mergeOperation.clear();selection.clear();selectionAnchor.reset();selectionFocus.reset();}
        if(action=="create" || action=="open" || action=="unlock") {
            if(active) throw std::logic_error("Close the current dataset first");
            path=a.value("path").toString();
            if(action=="create") {
                if(a.value("protected",true).toBool() && a.value("password").toString().isEmpty()) throw std::invalid_argument("Enter a password to create a password-protected dataset.");
                if(a.value("protected",true).toBool() && a.value("password")!=a.value("confirmation")) throw std::invalid_argument("Passwords do not match");
                const QFileInfo location(path);
                if(location.exists() && !a.value("overwrite").toBool()) {overwriteRequired=true;throw std::runtime_error((path+" already exists").toStdString());}
                if(!QDir().mkpath(location.absolutePath())) throw std::runtime_error("Cannot create dataset directory");
                gateway->create_configured(path.toStdString(),a.value("overwrite").toBool(),a.value("protected",true).toBool(),str(a.value("password")),str(a.value("name")),Currency(str(a.value("currency"))),QDate::currentDate().toString(Qt::ISODate).toStdString(),{str(a.value("dateFormat","YYYY-MM-DD")),a.value("defaultCategories",false).toBool()});observedSaved();
            } else {
                // An empty password has not been tried. Keep the welcome box so it can be typed.
                if(action=="unlock" && str(a.value("password")).empty()) throw std::invalid_argument("Enter a password.");
                canOpen=false;welcomePassword=false;
                try {gateway->open_controlled(path.toStdString(),action=="unlock"?std::optional(str(a.value("password"))):std::nullopt,context);}
                catch(const app::UnlockRequired&) {
                    if(action!="open" || !a.value("promptForPassword").toBool())throw;
                    welcomePassword=true;return;
                }
                catch(const std::invalid_argument&) {
                    if(action=="unlock") welcomePassword=true;
                    throw;
                }
                canOpen=true;if(gateway->repository().startup_import_cleanup())cleanupNoticePath=path;
                try { context.seal(); } catch (...) { gateway->close(); throw; }
            }
            startupCleanupNotice=action!="create" && (gateway->repository().startup_import_cleanup() || cleanupNoticePath==path);cleanupNoticePath.clear();
            deferReview=false; // Discovery is part of the background open/import refresh, not a file audit.
            sortAccount.reset();sortDocument=sortSettingsGroup();
            dateFormat=gateway->repository().date_format();amountFormat=gateway->repository().amount_format();active=true; selected.clear(); receipt.clear();clearChanges();
            if(action=="create"){QSettings settings;settings.remove(sortDocument);settings.sync();if(settings.status()!=QSettings::NoError)throw std::runtime_error("The file was created, but its sort preferences could not be reset. Reopen the file before continuing.");}
            loadBankMatchSettings();
            QSettings settings; settings.setValue("datasetPath",path); settings.sync();
            if(settings.status()!=QSettings::NoError) throw std::runtime_error("Dataset is open, but the startup path could not be saved in Settings");
            return;
        }
        if(action=="close") {if(a.value("skipAudit").toBool())gateway->close();else gateway->close_verified(context);clearChanges();active=false;selected.clear();receipt.clear();selectedBatch.clear();filter.clear();projected=true;sort=0;descending=true;return;}
        if(action=="change_password") {
            const auto current=str(a.value("current"));
            const auto password=str(a.value("password"));
            const auto confirmation=str(a.value("confirmation"));
            const bool remove=a.value("remove").toBool();
            if(remove) {
                if(!password.empty() || !confirmation.empty()) throw std::invalid_argument("Enter a password, or leave both new passwords empty to remove protection.");
            } else if(password!=confirmation) {
                throw std::invalid_argument("Passwords do not match");
            } else if(password.empty()) {
                throw std::invalid_argument("Enter a password.");
            }
            const auto update=gateway->change_password(current,password,remove);
            if(update==app::PasswordUpdate::unchanged) diagnosticUnchanged=true;
            else observedSaved();
            passwordNotice=update==app::PasswordUpdate::removed?"Password protection removed. Anyone with this file can open it."
                :update==app::PasswordUpdate::unchanged?"That is already the password for this file."
                :"Password changed. This file asks for the new password the next time it is opened.";
            return;
        }
        if(action=="cancel_merge") {preparedMerge.reset();mergeOperation.clear();transferMergePreview.clear();return;}
        if(action=="cancel_reapply") {preparedReapply.reset();reapplyOperation.clear();reapplyPreview.clear();return;}
        if(!active) throw std::logic_error("Open a dataset first");
        auto& repo=gateway->repository();
        if(action.startsWith("exchange_")) {
            if(repo.action_preparing())throw std::invalid_argument("Finish the import decisions before exporting or importing definitions.");
            exchangeMessage.clear();
            if(action=="exchange_qif_prepare") {
                qifExportAccounts.clear();for(const auto& item:app::qif_export_accounts(repo,context))qifExportAccounts.append(QVariantMap{{"id",QString::number(item.account.identity)},{"name",text(item.account.name)+(item.account.archived?" (archived)":"")},{"currency",text(item.account.currency.code())},{"start",dateText(item.first)},{"end",dateText(item.last)},{"checked",true}});
            } else if(action=="exchange_qif_export") {
                std::vector<app::QifExportRange> ranges;
                for(const auto& v:a.value("accounts").toList()){const auto r=v.toMap();ranges.push_back({r.value("id").toString().toLongLong(),parse_display_date(str(r.value("start")),dateFormat),parse_display_date(str(r.value("end")),dateFormat)});}
                const auto bytes=app::export_qif(repo,ranges,a.value("categories").toBool(),a.value("opening",true).toBool(),context);
                ui::exchange::publish(a.value("path").toString(),QByteArray::fromStdString(bytes),path,true,context);observedSaved();exchangeMessage="QIF export saved.";
            } else if(action=="exchange_export") {
                const auto bytes=ui::exchange::encode(repo,a.value("rules").toBool(),a.value("reports").toBool(),a.value("categories").toBool());
                ui::exchange::publish(a.value("path").toString(),bytes,path,false,context);observedSaved();exchangeMessage="iSpentIt export saved.";
            } else if(action=="exchange_read") {
                exchangeDocument={};exchangePreview.clear();
                QFile file(a.value("path").toString());if(!file.open(QIODevice::ReadOnly))throw std::runtime_error("Cannot open the export file.");
                if(file.size()>16*1024*1024)throw std::invalid_argument("The export file is too large.");
                exchangeDocument=ui::exchange::decode(file.read(16*1024*1024+1));
                exchangePreview=ui::exchange::preview(repo,exchangeDocument);exchangeToken=repo.action_token();
            } else if(action=="exchange_import") {
                if(exchangeDocument.isEmpty())throw std::invalid_argument("Open an iSpentIt export file first.");
                const auto request=ui::exchange::plan(repo,exchangeDocument,a,exchangeToken);
                if(request.rules || request.reports || !request.categories.empty()) {
                    const auto operation=identity();
                    try {repo.import_definitions(operation,request,context);}catch(...){
                        const auto failure=std::current_exception();bool completed=false;
                        try{completed=repo.definition_import_completed(operation,request);}catch(...){throw app::OperationOutcomeUnknown();}
                        if(!completed)std::rethrow_exception(failure);
                    }
                    observedSaved();exchangeDocument={};exchangePreview.clear();clearChanges();invalidate();reportsLoaded=false;
                    try{loadReports();if(repo.rules_supported())loadRules();}catch(...){throw std::runtime_error("Definitions were imported, but the screen could not refresh. Reopen the file before importing again.");}
                }
                exchangeDocument={};exchangePreview.clear();exchangeMessage="Selected definitions imported.";
            } else if(action=="exchange_cancel") {exchangeDocument={};exchangePreview.clear();qifExportAccounts.clear();}
            else throw std::invalid_argument("Unknown file command.");
            return;
        }
        if(action.startsWith("report_pdf_")) {
            if(action=="report_pdf_clear"){reportPdf.reset();reportPdfState.clear();return;}
            if(!reportSnapshot || reportResult.value("stale").toBool())throw std::runtime_error("Refresh the report before saving a PDF.");
            if(action=="report_pdf_layout") {
                reportPdf.reset();reportPdfState.clear();
                auto source=reportResult;
                const auto failures=repo.acceptance_review().failed_records;
                if(failures)source["warning"]=QString("This file has %1 imported records needing repair. They have no reportable amount.").arg(failures);
                auto document=ispentit::ui::pdf::layout(source,a,[&]{context.checkpoint();});
                auto image=ispentit::ui::pdf::preview(document,0);context.checkpoint();
                reportPdfState={{"count",document.pages.size()},{"page",0},{"image",image},{"smallText",document.scale<0.8},
                    {"path",ispentit::ui::pdf::suggestedFile(path,reportResult.value("name").toString())}};
                reportPdf=std::move(document);return;
            }
            if(!reportPdf)throw std::runtime_error("Preview the report before saving it.");
            if(action=="report_pdf_page") {
                const int page=a.value("page").toInt();auto image=ispentit::ui::pdf::preview(*reportPdf,page);context.checkpoint();reportPdfState["image"]=image;reportPdfState["page"]=page;return;
            }
            if(action=="report_pdf_save") {
                const auto destination=a.value("path").toString();const QFileInfo target(destination),source(path);
                if(target.absoluteFilePath()==source.absoluteFilePath() || (!target.canonicalFilePath().isEmpty() && target.canonicalFilePath()==source.canonicalFilePath()))throw std::runtime_error("Choose a different filename. This is the open iSpentIt file.");
                if(target.exists() && !a.value("overwrite").toBool())throw std::runtime_error("That file already exists. Confirm Replace or choose another filename.");
                ispentit::ui::pdf::save(destination,*reportPdf,[&]{context.checkpoint();},[&]{context.seal();});
                reportPdfState["saved"]=destination;return;
            }
            throw std::runtime_error("Unknown PDF action.");
        }
        if(action=="report_load"){loadReports();return;}
        if(action=="report_save"){
            reports::Catalog requested;requested.revision=a.value("revision").toString().toLongLong();
            for(const auto& item:a.value("reports").toList())requested.definitions.push_back(readReport(item.toMap()));
            try {repo.save_reports(requested);}catch(...){
                const auto failure=std::current_exception();
                try{loadReports();}catch(...){gateway->close();active=false;throw std::runtime_error("Reopen the file to check whether the report was saved.");}
                if(reportCatalog.revision!=requested.revision+1 || reportCatalog.definitions!=requested.definitions)std::rethrow_exception(failure);
            }
            observedSaved();loadReports();if(reportSnapshot){const auto found=std::find_if(reportCatalog.definitions.begin(),reportCatalog.definitions.end(),[&](const auto& d){return d.id==reportSnapshot->definition.id;});if(found==reportCatalog.definitions.end() || *found!=reportSnapshot->definition)reportResult["stale"]=true;}return;
        }
        if(action=="report_show"){
            if(!reportsLoaded)loadReports();
            const auto id=str(a.value("id"));const auto found=std::find_if(reportCatalog.definitions.begin(),reportCatalog.definitions.end(),[&](const auto& d){return d.id==id;});
            if(found==reportCatalog.definitions.end())throw std::invalid_argument("Save the report before showing it.");
            if(!a.value("history").toBool()){reportResult["stale"]=true;reportDetails.clear();}
            showReport(*found,context,a.value("drill").toMap());return;
        }
        if(action=="report_drill"){reportDrill(a);return;}
        if(reportLedgerActive && action=="begin_manual")throw std::invalid_argument("Open an account ledger to add a transaction.");
        if(action=="report_leave"){
            if(reportPriorAccount)repo.select_account(reportPriorAccount);
            reportLedgerActive=false;reportMembers.clear();reportRowInfo.clear();reportDetails.clear();
            filter=reportPriorFilter;sort=reportPriorSort;descending=reportPriorDescending;metadata.clear();cachedAccount.reset();cachedLedger.reset();cachedView.reset();selected.clear();selectedBatch.clear();selection.clear();selectionAnchor.reset();selectionFocus.reset();return;
        }
        if(action=="automatic_review_settings") {
            const auto kind=a.value("kind").toString();
            if(kind!="merge" && kind!="link")throw std::invalid_argument("Choose a matching setting.");
            const auto key=sortDocument+(kind=="merge"?"/AutoMerge":"/AutoLink");
            QSettings settings;const auto prior=settings.value(key);
            settings.setValue(key,a.value("enabled").toBool());settings.sync();
            if(settings.status()!=QSettings::NoError){
                if(prior.isValid())settings.setValue(key,prior);else settings.remove(key);
                throw std::runtime_error("The automatic matching setting could not be saved. Check that Settings is writable and try again.");
            }
            repo.local_preferences_changed();return;
        }
        if(action=="bank_match_account_settings") {
            if(bankMatchSettingsKey.isEmpty())throw std::runtime_error("Bank match settings are unavailable for this file.");
            bool valid=false;const auto id=a.value("account").toString().toLongLong(&valid);
            const bool optional=a.value("optional").toBool();
            if(!valid || id<=0)throw std::invalid_argument("Choose an account.");
            if(optional){
                const auto accounts=repo.accounts();
                if(std::none_of(accounts.begin(),accounts.end(),[&](const auto& account){return account.identity==id;}))
                    throw std::invalid_argument("Choose an active account.");
            }
            auto next=bankMatchOptionalAccounts;
            if(optional)next.insert(id);else next.erase(id);
            if(next==bankMatchOptionalAccounts)return;
            QStringList ids;
            for(const auto account:next){
                const auto setting=bankMatchAccountSetting(account);
                if(setting.isEmpty())throw std::runtime_error("The account could not be identified. Reopen the file and try again.");
                ids.push_back(setting);
            }
            QSettings settings;const auto prior=settings.value(bankMatchSettingsKey);
            if(ids.isEmpty())settings.remove(bankMatchSettingsKey);else settings.setValue(bankMatchSettingsKey,ids);
            settings.sync();
            if(settings.status()!=QSettings::NoError){
                if(prior.isValid())settings.setValue(bankMatchSettingsKey,prior);else settings.remove(bankMatchSettingsKey);
                throw std::runtime_error("The bank match setting could not be saved. Check that Settings is writable and try again.");
            }
            bankMatchOptionalAccounts=std::move(next);
            repo.local_preferences_changed();observedSaved();return;
        }
        if(action=="date_format") {
            const auto requested=str(a.value("format"));
            validate_date_format(requested);
            if(requested==dateFormat){diagnosticUnchanged=true;return;}
            if(reportLedgerActive)throw std::logic_error("Return to Settings to change the date format.");
            const auto year=QDate::currentDate().year();
            const auto reformat=[&](const QString& query){
                return text(app::reformat_search_period(str(query),year,dateFormat,requested));
            };
            auto nextFilter=reformat(filter);
            std::map<std::int64_t,QString> nextAccountFilters;
            for(const auto& [id,view]:accountViews)nextAccountFilters.emplace(id,reformat(view.filter));
            try {repo.set_date_format(requested);}
            catch(const app::OperationOutcomeUnknown&){throw;}
            catch(...) {
                const auto failure=std::current_exception();
                std::string saved;
                try {saved=repo.date_format();}
                catch(...){throw app::OperationOutcomeUnknown("Reopen the file to check whether the date format was saved.");}
                if(saved!=requested)std::rethrow_exception(failure);
            }
            observedSaved();
            try {
                dateFormat=requested;
                filter=std::move(nextFilter);
                for(auto& [id,query]:nextAccountFilters)accountViews.at(id).filter=std::move(query);
                metadata.clear();
                cachedView.reset();
                qifExportAccounts.clear();
                reportPdf.reset();
                reportPdfState.clear();
                if(reportSnapshot)reportResult["periods"]=reportRanges(*reportSnapshot);
                if(newManual && selected.value("newManual").toBool()){
                    auto editorDraft=selected.value("draft").toMap();
                    editorDraft["date"]=dateText(newManual->date);
                    selected["draft"]=editorDraft;
                } else if(selected.contains("ordinal"))inspect(selectedBatch,selectedOrdinal,context);
                if(historyLoaded)listHistory();
                rulePreview.clear();reapplyPreview.clear();bulkPreview.clear();changePreview.clear();
                transferCandidates.clear();transferMergePreview.clear();reviewLinkPreview.clear();
            } catch(...) {
                diagnosticPresentationFailed=true;
                gateway->close();active=false;
                selected.clear();selectedBatch.clear();
                throw std::runtime_error("The date format was saved, but the screen could not update. Reopen the file and check Settings.");
            }
            return;
        }
        if(action=="amount_format") {
            const AmountFormat requested{a.value("enabled").toBool(),str(a.value("style"))};
            validate_amount_format(requested);
            try {repo.set_amount_format(requested);}
            catch(...) {
                const auto failure=std::current_exception();
                try {amountFormat=repo.amount_format();}catch(...){gateway->close();active=false;throw std::runtime_error("Reopen the file to check whether the amount format was saved.");}
                invalidate();if(amountFormat!=requested)std::rethrow_exception(failure);
            }
            observedSaved();amountFormat=requested;invalidate();
            selected.clear();selectedBatch.clear();history.clear();entryHistory.clear();historyLoaded=false;historyFocus.clear();historyFocusBatch.clear();historyFocusOrdinal=-1;historyNotice.clear();historyCursor.clear();historyMore=false;cachedUndo.reset();cachedUndoLabel.clear();cachedUndoChange.clear();
            rulePreview.clear();reapplyPreview.clear();bulkPreview.clear();changePreview.clear();
            receipt.clear();changeReceipt.clear();bulkReceipt.clear();transferReceipt.clear();reapplyReceipt.clear();
            transferCandidates.clear();transferMergePreview.clear();reviewLinkPreview.clear();
            return;
        }
        if(action=="query" || action=="select_account")revealManual.reset();
        if(action=="redo_action" || action=="undo_action" || action=="undo_edit" || action=="undo_manual") {
            const bool redoing=action=="redo_action";
            diagnosticUnchanged=true; // Preview reads cannot have saved an Undo or Redo.
            const auto head=repo.action_head();
            if(!redoing && action!="undo_action" && (!head || (action=="undo_manual"?head->kind!=app::ActionKind::manual_creation:head->kind!=app::ActionKind::transaction)))throw std::logic_error("Undo the latest action first.");
            const app::ActionToken token=(redoing || action=="undo_action")?app::ActionToken{a.value("session").toString().toLongLong(),a.value("epoch").toString().toLongLong(),str(a.value(redoing?"head":"id"))}:repo.action_token();
            app::UndoPreview preview;
            if(redoing){const auto redo=repo.redo_history();if(redo.empty() || redo.front().id!=str(a.value("id")))throw std::logic_error("There is no action to redo.");preview.token=token;preview.action=redo.front();}
            else preview=repo.preview_undo(token.head,token);
            const auto operation=identity();
            diagnosticUnchanged=false;
            try {if(redoing)repo.redo_action(operation,preview);else repo.undo_action(operation,preview);}
            catch(...) {const auto failure=std::current_exception();std::optional<app::ActionReceipt> saved;
                try{saved=redoing?repo.redo_action_outcome(operation,preview):repo.undo_action_outcome(operation,preview);}catch(...){gateway->close();active=false;throw std::runtime_error("Reopen the file and check the transactions before trying again.");}
                if(!saved){
                    diagnosticUnchanged=true;
                    try {std::rethrow_exception(failure);}
                    catch(const app::RedoRuleHistoryError&){
                        throw std::runtime_error(preview.action.kind==app::ActionKind::opening
                            ?"iSpentIt couldn’t redo the opening balance change because it couldn’t verify the file’s rule history. The Undo is still in effect."
                            :"iSpentIt couldn’t redo the change because it couldn’t verify the file’s rule history. The Undo is still in effect.");
                    }
                }
            }
            observedSaved();
            const imports::Occurrence inspected{selectedBatch,selectedOrdinal};const auto priorSelection=selection;const auto priorFocus=selectionFocus,priorAnchor=selectionAnchor;
            selection.clear();selectionFocus.reset();selectionAnchor.reset();selected.clear();selectedBatch.clear();selectedCommittedToken.reset();
            const auto rows=repo.current_ledger();std::set<imports::Occurrence> retained;for(const auto& row:rows)retained.insert(row.identity);
            if(!inspected.batch.empty() && retained.contains(inspected))inspect(inspected.batch,inspected.ordinal,context);
            for(const auto& id:priorSelection)if(retained.contains(id))selection.insert(id);
            if(priorFocus && selection.contains(*priorFocus))selectionFocus=priorFocus;
            if(priorAnchor && selection.contains(*priorAnchor))selectionAnchor=priorAnchor;
            changePreview.clear();preparedChange.reset();bulkPreview.clear();preparedBulk.reset();rulePreview.clear();preparedApply.reset();preparedAccountApply.reset();importUndoPreview.clear();
            if(historyLoaded)listHistory();invalidate();return;
        }
        if(action=="review_load") {context.checkpoint("Preparing Review");return;}
        if(action=="link_exclusion_cancel"){preparedLinkExclusion.reset();linkExclusionPreview.clear();return;}
        if(action=="link_exclusion_preview"){
            preparedLinkExclusion.reset();linkExclusionPreview.clear();
            app::LinkExclusion rule;rule.identity=a.value("identity").toString().isEmpty()?identity():str(a.value("identity"));rule.field=str(a.value("field"));rule.expression=str(a.value("expression"));rule.account=a.value("account").toString().toLongLong();rule.regex=a.value("regex").toBool();rule.removed=a.value("removed").toBool();
            const auto preview=repo.preview_link_exclusion(rule);QVariantList comparisons;for(const auto& value:preview.comparisons)comparisons.push_back(text(value));
            preparedLinkExclusion=rule;linkExclusionGeneration=preview.generation;linkExclusionPreview={{"ready",true},{"comparisons",comparisons}};return;
        }
        if(action=="link_exclusion_save"){
            if(!preparedLinkExclusion)throw std::invalid_argument("Preview the exclusion first");
            const auto op=identity();try{repo.save_link_exclusion(op,*preparedLinkExclusion,linkExclusionGeneration);}catch(...){const auto failure=std::current_exception();std::optional<app::ReviewReceipt> outcome;try{outcome=repo.review_outcome(op);}catch(...){throw app::OperationOutcomeUnknown();}if(!outcome)std::rethrow_exception(failure);}
            preparedLinkExclusion.reset();linkExclusionPreview.clear();return;
        }
        if(reportLedgerActive && (action=="assign_transfer_batch" || action=="release_transfer_batch"))reportRequireMembers(selection);
        if(action=="assign_transfer_batch" || action=="release_transfer_batch") {
            if(selection.empty())throw std::invalid_argument("Select at least one transaction");
            const auto destinationId=a.value("destination").toString().toLongLong();
            const auto accounts=repo.accounts();const auto destination=std::find_if(accounts.begin(),accounts.end(),[&](const auto& account){return account.identity==destinationId;});
            const bool release=action=="release_transfer_batch";
            if(!release && destination==accounts.end())throw std::invalid_argument("Choose a destination account");
            if(release){
                app::CategorySelection request;request.account=repo.account().identity;request.generation=repo.ledger_edit_generation();request.category=str(a.value("category"));
                for(const auto& id:selection)request.selected.push_back({id,selection.size()==1?str(a.value("allocation")):std::string{}});
                const auto op=identity();
                try{ledgerUpdate=repo.assign_categories(op,request,context).ledger_update;}catch(...){const auto failure=std::current_exception();std::optional<app::ReviewReceipt> outcome;try{outcome=repo.review_outcome(op);}catch(...){throw app::OperationOutcomeUnknown();}if(!outcome)std::rethrow_exception(failure);}
                observedSaved();selected.clear();selectedBatch.clear();transferReceipt={{"summary","Categories changed. Undo reverses the whole selection."}};return;
            }
            const auto op=identity();std::vector<app::TransferRequest> requests;std::size_t serial=0;
            for(const auto& id:selection){
                context.checkpoint("Reading selected transfers");
                std::int64_t owner=repo.account().identity;
                if(reportLedgerActive){const auto found=reportMembers.find(id);if(found==reportMembers.end())throw std::invalid_argument("This transaction is not in the opened report.");owner=found->second;}
                const auto choice=read_transfer_choice(repo,{{"account",QString::number(owner)},{"batch",text(id.batch)},{"ordinal",static_cast<int>(id.ordinal)},{"allocation",selection.size()==1?a.value("allocation"):QVariant()}},false);
                const auto prefix=op+"-"+std::to_string(++serial);
                app::TransferRequest request{};request.action=app::TransferAction::retarget;request.mode=1;
                request.expected_sequence=a.value("sequence").toString().toLongLong();request.link=choice.linked?choice.link:prefix;
                request.kept=prefix+"-kept";request.left=choice.fact;request.batch_revision=choice.revision;request.payee=choice.payee;request.memo=choice.memo;
                {request.generated=transfers::Endpoint{destinationId,{"~transfer-"+prefix+"-destination",0},"generated"};request.generated_currency=destination->currency.definition_id();}
                requests.push_back(std::move(request));
            }
            try{repo.assign_transfer_batch(op,requests,context);}catch(...){const auto failure=std::current_exception();std::optional<app::ReviewReceipt> outcome;try{outcome=repo.review_outcome(op);}catch(...){throw app::OperationOutcomeUnknown();}if(!outcome)std::rethrow_exception(failure);}
            observedSaved();selected.clear();selectedBatch.clear();transferReceipt={{"summary","Transfers assigned. Undo reverses the whole batch."}};return;
        }
        if(action=="undo_transfer_assignment") {
            if(!repo.can_undo_transfer_assignment())throw std::invalid_argument("Later changes prevent transfer assignment Undo");
            const auto op=identity();try{repo.undo_review(op);}catch(...){const auto failure=std::current_exception();std::optional<app::ReviewReceipt> outcome;try{outcome=repo.review_outcome(op);}catch(...){throw app::OperationOutcomeUnknown();}if(!outcome)std::rethrow_exception(failure);}
            observedSaved();selected.clear();selectedBatch.clear();transferReceipt.clear();return;
        }
        if(action=="review_batch") {
            reviewFeedback.clear();
            std::vector<app::ReviewAnswer> answers;
            for(const auto& item:a.value("groups").toList()){
                const auto group=item.toMap();app::ReviewAnswer answer;const auto kind=group.value("answer").toString();
                if(kind=="link")answer.action=app::ReviewAction::link;
                else if(kind=="not_linked")answer.action=app::ReviewAction::not_linked;
                else if(kind=="accept_missing")answer.action=app::ReviewAction::accept_missing;
                else if(kind.isEmpty() || kind=="merge")answer.action=app::ReviewAction::merge;
                else throw std::invalid_argument("Choose a Review decision");
                answer.generation=group.value("generation").toString().toLongLong();answer.question=str(group.value("question"));
                for(const auto& value:group.value("selected").toList()){const auto row=value.toMap();answer.selected.push_back({str(row.value("batch")),static_cast<std::size_t>(row.value("ordinal").toUInt())});}
                if(group.contains("survivor")){const auto row=group.value("survivor").toMap();answer.survivor=imports::Occurrence{str(row.value("batch")),static_cast<std::size_t>(row.value("ordinal").toUInt())};}
                answer.left_allocation=str(group.value("leftAllocation"));answer.right_allocation=str(group.value("rightAllocation"));
                answers.push_back(std::move(answer));
            }
            const auto op=identity();app::ReviewReceipt receipt;
            try{receipt=repo.merge_review_batch(op,answers,context);}catch(...){const auto failure=std::current_exception();std::optional<app::ReviewReceipt> outcome;try{outcome=repo.review_outcome(op);}catch(...){throw app::OperationOutcomeUnknown();}if(!outcome)std::rethrow_exception(failure);receipt=*outcome;}
            const auto merges=std::count_if(answers.begin(),answers.end(),[](const auto& answer){return answer.action==app::ReviewAction::merge;});
            if(merges>0 && static_cast<std::size_t>(merges)<answers.size())
                reviewFeedback="Review decisions saved. Undo reverses them together.";
            else if(std::any_of(answers.begin(),answers.end(),[](const auto& answer){return answer.action==app::ReviewAction::not_linked || answer.action==app::ReviewAction::accept_missing;}))
                reviewFeedback="Transfer decisions saved. Undo reverses them together.";
            else if(receipt.linked_pairs>0)reviewFeedback=receipt.linked_pairs==1?QString("Linked 1 pair. Undo reverses it."):QString("Linked %1 pairs. Undo reverses them together.").arg(receipt.linked_pairs);
            diagnosticSaved=true;selected.clear();return;
        }
        if(action=="review_rejected_merge_preview"){
            reviewLinkPreview.clear();
            std::vector<imports::Occurrence> rows(selection.begin(),selection.end());
            const auto preview=repo.preview_rejected_transfer_merge(rows);
            if(preview.questions.empty())throw std::invalid_argument("These rows cannot be merged as a payment. Select a bank transaction and the extra entry for that payment.");
            const auto& question=preview.questions.front();
            const auto& partner=question.rows.back();
            QVariantList selectedRows,postingDetails;
            for(const auto& row:question.rows){
                selectedRows.push_back(QVariantMap{{"batch",text(row.identity.batch)},{"ordinal",static_cast<int>(row.identity.ordinal)}});
                postingDetails.push_back(QString("%1 · %2 · %3 · %4").arg(text(row.account_name),dateText(row.draft.date),text(row.draft.payee),
                                          money(row.draft.transaction.effective_total(),amountFormat)));
            }
            QVariantMap args{{"question",text(question.key)},{"generation",QString::number(preview.generation)},
                             {"answer","link"},{"onlyThisPair",true},{"selected",selectedRows},
                             {"leftAllocation",text(partner.suggested_left_allocation)},{"rightAllocation",text(partner.suggested_right_allocation)}};
            reviewLinkPreview={{"rejectedMerge",true},{"args",args},{"postings",postingDetails}};
            return;
        }
        if(action=="review_answer" || action=="review_link_preview") {
            reviewFeedback.clear();
            app::ReviewAnswer answer;answer.generation=a.value("generation").toString().toLongLong();answer.question=str(a.value("question"));
            const auto kind=a.value("answer").toString();answer.action=kind=="accept_missing"?app::ReviewAction::accept_missing:kind=="merge"?app::ReviewAction::merge:kind=="link"?app::ReviewAction::link:kind=="not_linked"?app::ReviewAction::not_linked:app::ReviewAction::separate;
            for(const auto& item:a.value("selected").toList()){const auto row=item.toMap();answer.selected.push_back({str(row.value("batch")),static_cast<std::size_t>(row.value("ordinal").toUInt())});}
            if(a.contains("survivor")){const auto row=a.value("survivor").toMap();answer.survivor=imports::Occurrence{str(row.value("batch")),static_cast<std::size_t>(row.value("ordinal").toUInt())};}
            answer.left_allocation=str(a.value("leftAllocation"));answer.right_allocation=str(a.value("rightAllocation"));answer.remainder_category=str(a.value("category"));answer.split_difference=a.value("splitDifference").toBool();
            if(action=="review_link_preview"){
                const auto sheet=repo.review_sheet();if(sheet.generation!=answer.generation)throw std::invalid_argument("The transactions changed. Review them again.");
                const auto q=std::find_if(sheet.questions.begin(),sheet.questions.end(),[&](const auto& value){return value.key==answer.question;});if(q==sheet.questions.end() || answer.selected.size()!=2)throw std::invalid_argument("Select one counterpart");
                const auto part=[&](const imports::Occurrence& id,const std::string& allocation){const auto row=std::find_if(q->rows.begin(),q->rows.end(),[&](const auto& r){return r.identity==id;});if(row==q->rows.end())throw std::invalid_argument("Transaction changed");const auto& aa=row->draft.transaction.allocations();if(allocation.empty() && aa.size()==1)return aa.front().amount;const auto found=std::find_if(aa.begin(),aa.end(),[&](const auto& v){return v.identity==allocation;});if(found==aa.end())throw std::invalid_argument("Choose the split to link");return found->amount;};
                const auto left=part(answer.selected[0],answer.left_allocation),right=part(answer.selected[1],answer.right_allocation);
                const auto magnitude=[](std::int64_t n)->std::uint64_t{return n<0?std::uint64_t(-(n+1))+1:std::uint64_t(n);};
                if(left.currency()!=right.currency() || left.units()==0 || right.units()==0 || (left.units()<0)==(right.units()<0))throw std::invalid_argument("Choose opposite amounts in the same currency");
                if(magnitude(left.units())!=magnitude(right.units())){
                    const auto minimum=std::min(magnitude(left.units()),magnitude(right.units()));const auto difference=std::max(magnitude(left.units()),magnitude(right.units()))-minimum;
                    if(minimum>INT64_MAX || difference>INT64_MAX)throw std::overflow_error("Amount exceeds display capacity");
                    reviewLinkPreview={{"args",a},{"common",money(Money(static_cast<std::int64_t>(minimum),left.currency()),amountFormat)},{"remainder",money(Money(static_cast<std::int64_t>(difference),left.currency()),amountFormat)}};return;
                }
            }
            const auto op=identity();app::ReviewReceipt receipt;
            const bool rejectedMerge=answer.question==app::rejected_transfer_merge_question;
            const bool follow=answer.action==app::ReviewAction::link && !rejectedMerge && !a.value("onlyThisPair").toBool() && automaticReviewPreference("AutoLink");
            if(follow){auto sealed=app::OperationContext::sealed;if(context.state.compare_exchange_strong(sealed,app::OperationContext::available))context.observeState();}
            try{receipt=follow?repo.link_review_group(op,answer,context):repo.answer_review(op,answer);}catch(...){const auto failure=std::current_exception();std::optional<app::ReviewReceipt> outcome;try{outcome=repo.review_outcome(op);}catch(...){throw app::OperationOutcomeUnknown();}if(!outcome)std::rethrow_exception(failure);receipt=*outcome;}
            if(receipt.linked_pairs>1)reviewFeedback=QString("Linked the selected pair and %1 additional %2. Undo reverses them together.").arg(receipt.linked_pairs-1).arg(receipt.linked_pairs==2?"pair":"pairs");
            if(rejectedMerge)reviewFeedback="Payment merged. Undo restores the extra entries and the previous decision.";
            diagnosticSaved=true;reviewLinkPreview.clear();selected.clear();
            if(answer.action==app::ReviewAction::merge && answer.survivor){selection={*answer.survivor};selectionFocus=answer.survivor;selectionAnchor=answer.survivor;}
            return;
        }
        if(action=="review_cancel_link"){reviewLinkPreview.clear();return;}
        if(action=="review_undo") {const auto op=identity();try{repo.undo_review(op);}catch(...){const auto failure=std::current_exception();std::optional<app::ReviewReceipt> outcome;try{outcome=repo.review_outcome(op);}catch(...){throw app::OperationOutcomeUnknown();}if(!outcome)std::rethrow_exception(failure);}diagnosticSaved=true;reviewLinkPreview.clear();selected.clear();return;}
        if(action=="unmerge") {
            const auto op=identity();
            try{repo.unmerge(op,std::vector<imports::Occurrence>(selection.begin(),selection.end()));}
            catch(...) {
                const auto failure=std::current_exception();
                std::optional<app::ReviewReceipt> outcome;
                try{outcome=repo.review_outcome(op);}catch(...){throw app::OperationOutcomeUnknown();}
                if(!outcome){diagnosticUnchanged=true;std::rethrow_exception(failure);}
            }
            diagnosticSaved=true;return;
        }
        if(action=="transfer_candidates"){
            transferCandidates.clear();candidateLink=a.value("link").toString();
            const auto links=repo.transfers();const auto found=std::find_if(links.begin(),links.end(),[&](const auto& value){return value.link.identity==str(a.value("link"));});
            if(found==links.end())throw std::invalid_argument("Choose a transfer");
            const auto& side=found->link.origin.endpoint.account==repo.account().identity?found->link.origin:found->link.destination;
            bool full=false;
            for(const auto& batch:repo.batches())if(batch.state==app::BatchState::pending && !batch.blocked){
                for(std::size_t ordinal=0;ordinal<batch.count;++ordinal){context.checkpoint("Finding amount-compatible bank entries");const auto row=repo.row({batch.id,ordinal});if(repo.transaction_accepted(row.identity) || row.matched_generated || !row.draft || row.decision.disposition!=imports::Disposition::include)continue;
                    for(const auto& allocation:row.draft->transaction.allocations())if(allocation.amount==side.amount){
                        bool used=false;for(const auto& link:links)for(const auto* end:{&link.link.origin,&link.link.destination})if(end->state!=transfers::State::removed){const transfers::Endpoint candidate{repo.account().identity,{batch.id,ordinal},allocation.identity};used|=end->endpoint==candidate || (end->attached_evidence && end->attached_evidence->endpoint==candidate) || (end->proposed_evidence && end->proposed_evidence->endpoint==candidate);}
                        if(used)continue;
                        if(transferCandidates.size()==100){full=true;break;}
                        transferCandidates.push_back(QVariantMap{{"batch",text(batch.id)},{"ordinal",static_cast<int>(ordinal)},{"allocation",text(allocation.identity)},{"label",dateText(row.draft->date)+" · "+text(row.draft->payee)+" · "+money(allocation.amount,amountFormat)}});
                    }
                    if(full)break;
                }
                if(full)break;
            }
            transferReceipt={{"summary",full?"First 100 amount-compatible candidates shown; inspect another source record to match it manually.":"Candidates share an exact amount. Check the imported transaction before choosing a match; equal amounts alone do not establish a match."}};
            return;
        }
        if(action.startsWith("transfer_")){
            std::string operation=str(a.value("operation"));
            app::TransferRequest request{};
            if(action=="transfer_merge_apply"){
                if(!preparedMerge || str(a.value("preview"))!=text(mergeOperation))throw std::logic_error("Review the merge preview first");
                request=*preparedMerge;operation=mergeOperation;
            }else{
            request.link=str(a.value("link"));request.expected_sequence=a.value("sequence").toString().toLongLong();
            if(action=="transfer_manual"){
                request.action=app::TransferAction::manual;request.destination=a.value("destination").toString().toLongLong();request.amount=evaluate_amount(str(a.value("amount")),repo.account().currency,amountFormat);request.date=str(a.value("date"));request.payee=str(a.value("payee"));request.memo=str(a.value("memo"));
            }else if(action=="transfer_from_draft"){
                request.action=app::TransferAction::from_draft;request.origin=imports::Occurrence{selectedBatch,selectedOrdinal};request.allocation=str(a.value("allocation"));request.batch_revision=selectedRevision;request.destination=a.value("destination").toString().toLongLong();
            }else if(action=="transfer_accept")request.action=app::TransferAction::accept;
            else if(action=="transfer_commit")request.action=app::TransferAction::commit_local;
            else if(action=="transfer_clear")request.action=app::TransferAction::clear_local;
            else if(action=="transfer_clear_row"){
                const imports::Occurrence id{str(a.value("batch")),static_cast<std::size_t>(a.value("ordinal").toUInt())};
                const auto account=repo.account().identity;const transfers::Link* found=nullptr;
                for(const auto& value:repo.transfers())for(const auto* side:{&value.link.origin,&value.link.destination}){
                    if(side->state==transfers::State::removed || side->endpoint.account!=account || side->endpoint.entry!=id)continue;
                    if(found)throw std::invalid_argument("Choose which split to transfer.");
                    found=&value.link;
                }
                if(!found)throw std::invalid_argument("Transfer entry is unavailable");
                request.action=app::TransferAction::clear_local;request.link=found->identity;
            }else if(action=="transfer_match"){
                request.action=app::TransferAction::propose_match;const imports::Occurrence id{a.contains("batch")?str(a.value("batch")):selectedBatch,a.contains("ordinal")?a.value("ordinal").toUInt():selectedOrdinal};
                const auto row=repo.row(id);if(!row.draft)throw std::invalid_argument("Choose a valid bank entry");
                const auto& allocations=row.draft->transaction.allocations();const auto allocation=std::find_if(allocations.begin(),allocations.end(),[&](const auto& value){return value.identity==str(a.value("allocation"));});if(allocation==allocations.end())throw std::invalid_argument("Choose a split from the imported transaction");
                const auto batches=repo.batches();const auto batch=std::find_if(batches.begin(),batches.end(),[&](const auto& b){return b.id==id.batch;});if(batch==batches.end())throw std::invalid_argument("Import unavailable");request.batch_revision=batch->revision;
                request.evidence=transfers::BankEvidence{{repo.account().identity,id,allocation->identity},allocation->amount,row.draft->date};
            }else if(action=="transfer_unmatch"){
                request.action=app::TransferAction::discard_match;for(const auto& value:repo.transfers())if(value.link.identity==request.link){const auto& side=value.link.origin.endpoint.account==repo.account().identity?value.link.origin:value.link.destination;request.evidence=side.proposed_evidence;}
            }else if(action=="transfer_merge"){
                const auto endpoint_of=[&](const char* prefix){const auto name=QString::fromLatin1(prefix);return QVariantMap{{"account",a.value(name+"Account")},{"batch",a.value(name+"Batch")},{"ordinal",a.value(name+"Ordinal")},{"allocation",a.value(name+"Allocation")}};};
                const auto left=read_transfer_choice(repo,endpoint_of("left"));
                const auto right=read_transfer_choice(repo,endpoint_of("right"));
                if(left.fact.endpoint==right.fact.endpoint)throw std::invalid_argument("Choose two splits");
                if(left.linked && right.linked && left.link!=right.link)throw std::invalid_argument("These splits belong to different transfers. Choose splits from the same transfer.");
                if(left.linked && right.linked)throw std::invalid_argument("Invalid transfer relationship");
                const bool leftOrigin=left.fact.manually_entered || (!right.fact.manually_entered && left.fact.endpoint.account<=right.fact.endpoint.account);
                const auto& origin=leftOrigin?left:right;
                request.action=app::TransferAction::merge;request.mode=0;request.kept=operation+"-kept";
                request.link=left.linked?left.link:right.linked?right.link:request.link.empty()?operation:request.link;
                request.left=left.fact;request.right=right.fact;request.batch_revision=left.revision;request.right_revision=right.revision;
                request.payee=origin.payee;request.memo=origin.memo;
                const auto preview=repo.preview_transfer(request);
                if(preview.change.units()!=0){
                    preparedMerge=request;mergeOperation=operation;
                    transferMergePreview={{"id",text(operation)},{"note",text(preview.note)},{"balanceImpact",balanceImpact(preview.before,preview.change,preview.after,amountFormat)}};
                    return;
                }
            }else if(action=="transfer_retarget"){
                const auto choice=read_transfer_choice(repo,QVariantMap{{"account",QString::number(repo.account().identity)},{"batch",a.value("batch")},{"ordinal",a.value("ordinal")},{"allocation",a.value("allocation")}});
                request.action=app::TransferAction::retarget;request.kept=operation+"-kept";request.left=choice.fact;request.batch_revision=choice.revision;
                request.payee=choice.payee;request.memo=choice.memo;request.link=choice.linked?choice.link:request.link;
                request.mode=a.value("mode").toInt();
                if(request.mode==1){
                    const auto destinationId=a.value("destination").toString().toLongLong();
                    const auto accounts=repo.accounts();
                    const auto destination=std::find_if(accounts.begin(),accounts.end(),[&](const auto& item){return item.identity==destinationId;});
                    if(destination==accounts.end())throw std::invalid_argument("Choose a destination account");
                    const auto generatedBatch=str(a.value("generatedBatch"));
                    if(generatedBatch.empty())throw std::invalid_argument("Choose a destination account");
                    request.generated=transfers::Endpoint{destination->identity,{generatedBatch,0},"generated"};
                    request.generated_currency=destination->currency.definition_id();
                    request.category_id.clear();request.category_path.clear();
                }else if(request.mode==0){
                    if(choice.fact.generated)throw std::invalid_argument("Nothing was changed. This entry was created for the transfer. Change the category on the original transaction in the other account, and this entry will be removed.");
                    request.category_id=str(a.value("categoryId"));request.category_path=str(a.value("categoryPath"));
                    request.generated.reset();request.generated_currency.clear();
                }else throw std::invalid_argument("Unknown transfer command");
            }else throw std::invalid_argument("Unknown transfer command");
            }
            std::optional<app::TransferReceipt> result;
            try{result=repo.apply_transfer(operation,request);}catch(...){const auto failure=std::current_exception();try{result=repo.transfer_outcome(operation);if(result)result=repo.apply_transfer(operation,request);}catch(...){gateway->close();active=false;selected.clear();selectedBatch.clear();throw std::runtime_error("Transfer outcome could not be confirmed. Reopen and inspect transfers before retrying.");}if(!result)std::rethrow_exception(failure);}
            transferReceipt={{"operation",text(operation)},{"summary","Transfer operation saved · "+balanceImpact(result->before,result->change,result->after,amountFormat)},{"balanceImpact",balanceImpact(result->before,result->change,result->after,amountFormat)}};observedSaved();
            transferCandidates.clear();candidateLink.clear();preparedMerge.reset();mergeOperation.clear();transferMergePreview.clear();
            if(selectedBatch.starts_with("~transfer-")){
                bool present=false;const auto account=repo.account().identity;
                for(const auto& value:repo.transfers())for(const auto* side:{&value.link.origin,&value.link.destination})
                    present=present || (side->state!=transfers::State::removed && side->endpoint.account==account && side->endpoint.entry==imports::Occurrence{selectedBatch,selectedOrdinal});
                if(!present){selected.clear();selectedBatch.clear();selection.clear();selectionAnchor.reset();selectionFocus.reset();}
            }
            try {if(!selectedBatch.empty())inspect(selectedBatch,selectedOrdinal,context);} catch(...) {gateway->close();active=false;selected.clear();selectedBatch.clear();throw std::runtime_error("Transfer operation was saved, but its selection could not be refreshed. Reopen and inspect transfers before retrying.");}
            return;
        }
        if(action=="preview_account_deletion") {
            accountDeletionToken.reset();accountDeletionIdentity=0;
            accountDeletionClears=repo.preview_account_deletion();
            accountDeletionToken=repo.action_token();accountDeletionIdentity=repo.account().identity;
            return;
        }
        if(action=="rename_account" || action=="archive_account" || action=="reactivate_account" || action=="delete_account" || action=="correct_opening" || action=="reassign_currency" || action=="undo_account") {
            auto operation=str(a.value("operation"));if(operation.empty()) operation=identity();
            const bool move=action=="archive_account" || action=="delete_account";
            auto matches=[&](const app::AccountCommandReceipt& saved){
                if(action=="rename_account") return saved.name==str(a.value("name"));
                if(action=="archive_account") return saved.kind==1;
                if(action=="reactivate_account") return saved.kind==2;
                if(action=="delete_account") return saved.kind==3 && saved.retired;
                if(action=="correct_opening") return saved.kind==4 && saved.opening_date==str(a.value("date")) && saved.opening==evaluate_amount(str(a.value("amount")),saved.currency,amountFormat);
                if(action=="reassign_currency") return saved.kind==5 && saved.currency==Currency(str(a.value("currency")));
                return saved.kind==6;
            };
            auto settle=[&]{
                PresentationRead observation{diagnosticPresentationFailed};
                if(move){
                    selected.clear();selectedBatch.clear();selection.clear();selectionAnchor.reset();selectionFocus.reset();receipt.clear();
                    if(!repo.account_selected() || repo.account().archived){
                        const auto live=repo.accounts();
                        if(!live.empty()) repo.select_account(live.front().identity);
                        else repo.release_account_selection();
                    }
                    return;
                }
                if(repo.account_selected() && !selectedBatch.empty()) inspect(selectedBatch,selectedOrdinal,context);
            };
            try {
                if(action=="rename_account") repo.rename_account(operation,str(a.value("name")));
                else if(action=="archive_account") repo.archive_account(operation);
                else if(action=="reactivate_account") repo.reactivate_account(operation);
                else if(action=="delete_account") {
                    if(a.value("confirmedHistory").toBool() && (!accountDeletionToken || repo.account().identity!=accountDeletionIdentity))throw std::logic_error("Review account deletion again before confirming.");
                    repo.delete_account(operation,a.value("confirmedHistory").toBool()?accountDeletionToken:std::nullopt);
                }
                else if(action=="correct_opening") {const auto acct=repo.account();repo.correct_opening(operation,str(a.value("date")),evaluate_amount(str(a.value("amount")),acct.currency,amountFormat));}
                else if(action=="reassign_currency") repo.reassign_currency(operation,Currency(str(a.value("currency"))));
                else repo.undo_account_operation(operation,str(a.value("undoOf")));
            } catch(...) {
                const auto failure=std::current_exception();
                std::optional<app::AccountCommandReceipt> saved;
                try {saved=repo.account_command_outcome(operation);}
                catch(...) {gateway->close();active=false;selected.clear();receipt.clear();selectedBatch.clear();throw std::runtime_error("Account command outcome is uncertain. Reopen and inspect the account before retrying.");}
                if(!saved || !matches(*saved)) std::rethrow_exception(failure);
            }
            observedSaved();settle();
            return;
        }
        if(action=="select_account" || action=="create_account") {
            if(reportLedgerActive){
                reportLedgerActive=false;reportMembers.clear();reportRowInfo.clear();reportDetails.clear();
                repo.select_account(reportPriorAccount);filter=reportPriorFilter;sort=reportPriorSort;descending=reportPriorDescending;
                selected.clear();selectedBatch.clear();selection.clear();selectionAnchor.reset();selectionFocus.reset();
            }
            bool valid=false;const auto id=a.value("id").toString().toLongLong(&valid);
            if(!valid || id<=0)throw std::invalid_argument("Choose a valid account");
            if(action=="create_account") {
                // Identity and date come from the unchanged creation request, so
                // retry after a lost acknowledgement cannot create another account.
                const auto name=str(a.value("name")),date=str(a.value("date"));const Currency currency(str(a.value("currency")));
                try {repo.create_account(id,name,currency,date);}
                catch(...) {
                    const auto failure=std::current_exception();std::optional<app::AccountCreation> saved;
                    try {saved=repo.account_creation_outcome(id);}
                    catch(...) {
                        gateway->close();active=false;selected.clear();selectedBatch.clear();clearChanges();
                        throw std::runtime_error("Account creation could not be confirmed. Reopen and inspect the account list before retrying.");
                    }
                    if(!saved || saved->name!=name || saved->currency!=currency || saved->date!=date)std::rethrow_exception(failure);
                }
            }
            if(action=="create_account")observedSaved();
            std::optional<std::int64_t> priorAccount;std::optional<AccountView> priorView;
            if(repo.account_selected()){priorAccount=repo.account().identity;priorView=AccountView{filter,projected,sort,descending,selectedBatch,selectedOrdinal,selection,selectionAnchor,selectionFocus};}
            try {repo.select_account(id);}
            catch(...) {
                if(action!="create_account")throw;
                diagnosticPresentationFailed=true;
                gateway->close();active=false;selected.clear();selectedBatch.clear();clearChanges();
                throw std::runtime_error("Account was created, but could not be selected. Reopen and inspect the account list before retrying.");
            }
            selected.clear();selectedBatch.clear();receipt.clear();clearChanges();
            selection.clear();selectionAnchor.reset();selectionFocus.reset();filter.clear();projected=true;sort=0;descending=true;
            if(priorAccount) accountViews.insert_or_assign(*priorAccount,std::move(*priorView));
            if(const auto saved=accountViews.find(id);saved!=accountViews.end()){
                const auto& view=saved->second;filter=view.filter;projected=view.projected;sort=view.sort;descending=view.descending;selection=view.selection;selectionAnchor=view.anchor;selectionFocus=view.focus;
                if(!view.batch.empty()) {
                    inspect(view.batch,view.ordinal,context,Inspection::restore_account);
                    if(selectedBatch.empty()) {
                        const imports::Occurrence unavailable{view.batch,view.ordinal};
                        selection.erase(unavailable);
                        if(selectionAnchor==unavailable)selectionAnchor.reset();
                        if(selectionFocus==unavailable)selectionFocus.reset();
                    }
                }
            }
            if(a.value("reveal").toBool()){
                filter.clear();projected=true;selection.clear();selectionAnchor.reset();selectionFocus.reset();
                inspect(str(a.value("batch")),a.value("ordinal").toUInt(),context);
                if(!a.value("sourceOnly").toBool()){
                    selection.insert({selectedBatch,selectedOrdinal});
                    selectionFocus=imports::Occurrence{selectedBatch,selectedOrdinal};
                }
            }
        }
        else if(action=="category_list") {catalog();}
        else if(action=="category_select") {selectCategory(str(a.value("id")));}
        else if(action=="cancel_category_preview") {preparedCategory.reset();categoryOperation.clear();categoryPreview.clear();}
        else if(action=="preview_category") {
            preparedCategory.reset();categoryOperation.clear();categoryPreview.clear();
            const auto current=repo.category_catalog();catalog();
            if(a.value("revision").toString().toLongLong()!=current.revision)throw std::invalid_argument("Categories changed. Refresh and review the category edit.");
            const auto actionName=a.value("action").toString();
            app::CategoryAction actionType;
            if(actionName=="create")actionType=app::CategoryAction::create;
            else if(actionName=="rename")actionType=app::CategoryAction::rename;
            else if(actionName=="set_income")actionType=app::CategoryAction::set_income;
            else if(actionName=="move")actionType=app::CategoryAction::move;
            else if(actionName=="archive")actionType=app::CategoryAction::archive;
            else if(actionName=="unarchive")actionType=app::CategoryAction::unarchive;
            else if(actionName=="delete")actionType=app::CategoryAction::erase;
            else throw std::invalid_argument("Unknown category action");
            app::CategoryRequest request{actionType,actionType==app::CategoryAction::create?identity():str(a.value("id")),str(a.value("name")),str(a.value("parent")),a.value("group").toBool()?CategoryKind::group:CategoryKind::leaf,a.value("income").toBool()};
            auto preview=repo.preview_category_change(request);preparedCategory=preview;categoryOperation=identity();categoryDeletionToken=repo.action_token();
            categoryPreview={{"id",text(categoryOperation)},{"clearsHistory",preview.clears_history},{"summary",actionName+" · "+(preview.before?text(preview.before->name):"(new)")+" → "+text(preview.after.name)+"\nParent: "+(preview.after.parent.empty()?QString("Standalone"):categoryById.value(text(preview.after.parent)).toMap().value("path",text(preview.after.parent)).toString())+"\n"+(preview.after.deleted?"Deleted":preview.after.archived?"Archived":"Active")}};
        } else if(action=="apply_category") {
            categoryReceipt.clear();
            if(a.contains("income")) {
                // The checkbox is an immediate command: validate and save in one worker turn.
                preparedCategory.reset();categoryOperation.clear();categoryPreview.clear();
                const app::CategoryRequest request{app::CategoryAction::set_income,str(a.value("id")),{},{},CategoryKind::leaf,a.value("income").toBool()};
                auto preview=repo.preview_category_change(request);
                bool validRevision=false;const auto expected=a.value("revision").toString().toLongLong(&validRevision);
                if(!validRevision || preview.catalog_revision!=expected)throw std::invalid_argument("Categories changed. Refresh and try again.");
                preparedCategory=std::move(preview);categoryOperation=identity();a["preview"]=text(categoryOperation);
            }
            if(!preparedCategory || str(a.value("preview"))!=categoryOperation)throw std::logic_error("Review a category change first");
            const auto preview=*preparedCategory;std::optional<app::CategoryReceipt> result;
            try {result=repo.apply_category_change(categoryOperation,preview.request,preview.catalog_revision,a.value("confirmedHistory").toBool()?categoryDeletionToken:std::nullopt);}
            catch(...) {
                const auto failure=std::current_exception();
                try {result=repo.category_change_outcome(categoryOperation);}
                catch(...) {gateway->close();active=false;selected.clear();selectedBatch.clear();clearChanges();throw std::runtime_error("Category change outcome is uncertain. Reopen the file and inspect category history before retrying.");}
                if(!result)std::rethrow_exception(failure);
            }
            categoryReceipt={{"operation",text(result->operation)},{"summary","Category updated"}};observedSaved();
            preparedCategory.reset();categoryOperation.clear();categoryPreview.clear();
            try {
                catalogLoaded=false;catalog();selectCategory(result->after.identity);
                if(incomeOnly) {
                    // Keep the transaction snapshots. Only mutation guards and Undo eligibility change.
                    const auto generation=QString::number(repo.ledger_edit_generation());
                    if(!metadata.isEmpty()) {
                        metadata["reviewGeneration"]=generation;metadata["canUndoReview"]=false;
                        metadata["canUndoTransferAssignment"]=false;
                        auto rollback=metadata.value("rollback").toMap();rollback["token"]=generation;metadata["rollback"]=rollback;
                    }
                } else if(!selectedBatch.empty())inspect(selectedBatch,selectedOrdinal,context);
            }
            catch(...) {const auto saved=categoryReceipt;gateway->close();active=false;selected.clear();selectedBatch.clear();clearChanges();categoryReceipt=saved;throw std::runtime_error("Category change was saved, but its refreshed view could not be loaded. Reopen and inspect category history; do not apply it again.");}
        } else if(action=="history") {listHistory(a.value("before").toString().toLongLong(),a.value("append").toBool());}
        else if(action=="entry_history") {
            const imports::Occurrence id{str(a.value("batch")),a.value("ordinal").toUInt()};inspect(id.batch,id.ordinal,context);listHistory(0,false,id);
            for(int pages=1;pages<40 && historyMore && !historyFocus.isEmpty();++pages){bool listed=false;for(const auto& row:history)if(row.toMap().value("id").toString()==historyFocus){listed=true;break;}if(listed)break;listHistory(historyCursor.toLongLong(),true,id);}
        } else if(action=="cancel_change") {preparedChange.reset();preparedOperation.clear();changePreview.clear();}
        else if(action=="preview_change") {
            preparedChange.reset();preparedOperation.clear();changePreview.clear();
            const auto kind=a.value("kind").toString();
            const bool historyUndo=kind=="undo" && a.contains("batch") && a.contains("ordinal");
            if(!historyUndo && (selectedBatch.empty() || !selected.value("committed").toBool()))throw std::logic_error("Select an accepted transaction first");
            const imports::Occurrence id=historyUndo?imports::Occurrence{str(a.value("batch")),a.value("ordinal").toUInt()}:imports::Occurrence{selectedBatch,selectedOrdinal};
            const auto entry=repo.committed_entry(id);
            if(kind!="undo" && (!selectedCommittedToken || entry.token!=*selectedCommittedToken))throw std::logic_error("This transaction changed. Refresh and review it before editing.");
            app::ChangeRequest request{app::ChangeKind::remove,id,std::nullopt,{}};
            if(kind=="correct") {request.kind=app::ChangeKind::correct;request.correction=editedDraft(a,entry.current.draft.transaction.original_imported_amount(),repo,&entry.current.draft,&entry.source,amountFormat);}
            else if(kind=="undo") {request.kind=app::ChangeKind::undo;request.undo_of=str(a.value("operation"));}
            else if(kind!="remove")throw std::invalid_argument("Unknown committed change");
            auto preview=repo.preview_committed_change(request);
            preparedOperation=identity();preparedChange=preview;
            auto impact=balanceImpact(preview.before,preview.change,preview.after,amountFormat);
            if(!preview.relationship.empty())impact+="\n"+text(preview.relationship);
            changePreview={{"id",text(preparedOperation)},{"title",changeName(request.kind)+" preview"},
                {"applyLabel",request.kind==app::ChangeKind::correct?"Apply correction":request.kind==app::ChangeKind::remove?"Remove transaction":"Apply Undo"},
                {"balanceImpact",impact},
                {"snapshots",QVariantList{snapshotMap(preview.before_entry,"Before",dateFormat,amountFormat),snapshotMap(preview.after_entry,"After",dateFormat,amountFormat)}}};
        } else if(action=="apply_change") {
            changeReceipt.clear();
            if(!preparedChange || str(a.value("preview"))!=preparedOperation)throw std::logic_error("Review a fresh committed-change preview first");
            const auto preview=*preparedChange;
            std::optional<app::ChangeReceipt> result;
            context.checkpoint("Saving changes");
            try {result=repo.apply_committed_change_with_catalog(preparedOperation,preview.request,preview.expected,preview.preview_sequence,preview.catalog_revision);}
            catch(...) {
                const auto failure=std::current_exception();
                try {result=repo.committed_change_outcome(preparedOperation);}
                catch(...) {gateway->close();active=false;selected.clear();selectedBatch.clear();clearChanges();throw std::runtime_error("iSpentIt could not confirm whether your change was saved. Reopen the file and check the transaction before trying again.");}
                if(!result)std::rethrow_exception(failure);
            }
            changeReceipt={{"operation",text(result->operation)},{"summary",changeName(result->kind)+" applied · "+balanceImpact(result->before,result->change,result->after,amountFormat)}};observedSaved();
            preparedChange.reset();preparedOperation.clear();changePreview.clear();
            try {inspect(result->identity.batch,result->identity.ordinal,context);if(historyLoaded)listHistory();}
            catch(...) {
                const auto saved=changeReceipt;gateway->close();active=false;selected.clear();selectedBatch.clear();clearChanges();changeReceipt=saved;
                throw std::runtime_error("Your change was saved, but the screen could not update. Reopen the file and check the transaction before making more changes.");
            }
        } else if(action=="cancel_bulk") {preparedBulk.reset();bulkOperation.clear();bulkPreview.clear();}
        else if(action=="preview_bulk") {
            preparedBulk.reset();bulkOperation.clear();bulkPreview.clear();
            catalog();
            const auto kind=a.value("kind").toString();
            app::BulkRequest request{kind=="remove"?app::ChangeKind::remove:kind=="category"?app::ChangeKind::correct:app::ChangeKind::undo,{selection.begin(),selection.end()},str(a.value("category")),{}};
            if(kind=="undo"){request.undo_of=str(a.value("operation"));const auto original=repo.bulk_outcome(request.undo_of);if(!original)throw std::invalid_argument("Bulk operation was not found");request.identities=original->request.identities;}
            else if(kind!="remove" && kind!="category")throw std::invalid_argument("Unknown bulk action");
            auto preview=repo.preview_bulk(request);QStringList lines;
            for(const auto& entry:preview.entries){
                lines<<dateText(entry.before_entry.draft.date)+" · "+text(entry.before_entry.draft.payee)+" · "+money(entry.before_entry.draft.transaction.effective_total(),amountFormat);
                lines<<(entry.before_entry.active?"Before: active":"Before: removed")<< (entry.after_entry.active?"After: active":"After: removed");
                const auto& before=entry.before_entry.draft.transaction.allocations();const auto& after=entry.after_entry.draft.transaction.allocations();
                for(std::size_t i=0;i<before.size();++i)lines<<"  "+money(before[i].amount,amountFormat)+" · "+allocationMap(before[i],categoryById,amountFormat).value("categoryDisplay").toString()+" → "+allocationMap(after[i],categoryById,amountFormat).value("categoryDisplay").toString()+" · "+text(before[i].memo);
            }
            bulkOperation=identity();preparedBulk=preview;
            bulkPreview={{"id",text(bulkOperation)},{"title",(request.kind==app::ChangeKind::remove?QString("Delete "):request.kind==app::ChangeKind::correct?QString("Change category for "):QString("Undo changes to "))+QString::number(preview.entries.size())+" transactions"},{"impact",balanceImpact(preview.before,preview.change,preview.after,amountFormat)},{"lines",lines}};
        } else if(action=="apply_bulk") {
            bulkReceipt.clear();if(!preparedBulk || str(a.value("preview"))!=bulkOperation)throw std::logic_error("Review a fresh bulk preview first");
            std::optional<app::BulkReceipt> result;
            try{result=repo.apply_bulk(bulkOperation,*preparedBulk);}
            catch(...){const auto failure=std::current_exception();try{result=repo.bulk_outcome(bulkOperation);}catch(...){gateway->close();active=false;selected.clear();selectedBatch.clear();throw std::runtime_error("Bulk outcome is uncertain. Reopen and check Change history before retrying.");}if(!result)std::rethrow_exception(failure);}
            bulkReceipt={{"operation",text(result->operation)},{"summary",changeName(result->request.kind)+" applied to "+QString::number(result->entries.size())+" transactions · "+balanceImpact(result->before,result->change,result->after,amountFormat)}};observedSaved();
            preparedBulk.reset();bulkOperation.clear();bulkPreview.clear();
            selected.clear();selectedBatch.clear();selectedCommittedToken.reset();
            try{if(historyLoaded)listHistory();}catch(...){throw std::runtime_error("Bulk change was saved, but history could not be refreshed. Reopen and check Change history; do not apply it again.");}
        } else if(action=="rules_reapply_preview") {
            if(!repo.rules_supported()) throw std::invalid_argument("Rules are not enabled for this dataset");
            preparedReapply.reset();reapplyOperation.clear();reapplyPreview.clear();
            auto preview=repo.preview_rule_reapply(a.value("replaceManual").toBool(),str(a.value("undoOf")),context);
            QStringList lines;
            for(const auto& record:preview.records){
                lines<<dateText(record.before.date)+" · "+text(record.before.payee);
                for(const auto& diff:record.diffs) lines<<fieldName(diff.field)+" · "+text(diff.before_text)+" -> "+text(diff.after_text)+" · "+diffWording(diff.removed,diff.assigned);
            }
            for(const auto& skip:preview.skips) lines<<text(skip.note);
            QString omitted;
            if(lines.size()>40){omitted=QString::number(lines.size()-40)+" lines omitted.";lines=lines.mid(0,40);lines<<omitted;}
            reapplyOperation=identity();preparedReapply=std::move(preview);
            const auto& request=preparedReapply->request;
            reapplyPreview={{"id",text(reapplyOperation)},{"title",request.undo_of.empty()?QString("Reapply rules to this account"):QString("Undo rule reapply")},
                {"evaluated",static_cast<int>(request.evaluated)},{"changed",static_cast<int>(request.changed)},
                {"impact",balanceImpact(preparedReapply->before,preparedReapply->change,preparedReapply->after,amountFormat)+"\nAccount balance is unchanged."},
                {"lines",lines},{"omitted",omitted},{"replaceManual",request.replace_manual},
                {"rulesetRevision",QString::number(request.ruleset_revision)},{"catalogRevision",QString::number(request.catalog_revision)},
                {"undoOf",text(request.undo_of)},{"previewSequence",QString::number(request.preview_sequence)}};
        } else if(action=="rules_reapply_apply") {
            reapplyReceipt.clear();
            if(!preparedReapply || str(a.value("preview"))!=reapplyOperation) throw std::logic_error("Review a fresh rule reapply preview first");
            const auto request=preparedReapply->request;const auto operation=reapplyOperation;
            std::optional<app::RuleReapplyReceipt> result;
            try {result=repo.apply_rule_reapply(operation,request,context);}
            catch(...) {
                const auto failure=std::current_exception();
                try {result=repo.rule_reapply_outcome(operation);}
                catch(...) {gateway->close();active=false;selected.clear();selectedBatch.clear();clearChanges();throw std::runtime_error("Rule reapply outcome is uncertain. Reopen and check Change history before retrying.");}
                if(!result){preparedReapply.reset();reapplyOperation.clear();reapplyPreview.clear();std::rethrow_exception(failure);}
            }
            if(result->operation.empty())diagnosticUnchanged=true;else observedSaved();
            reapplyReceipt=result->operation.empty()?QVariantMap{{"operation",QString()},{"summary","No accepted transactions were changed"}}
                :QVariantMap{{"operation",text(result->operation)},{"summary",(request.undo_of.empty()?QString("Rule reapply "):QString("Undo rule reapply "))+"changed "+QString::number(result->request.changed)+" accepted transactions · "+balanceImpact(result->before,result->change,result->after,amountFormat)}};
            preparedReapply.reset();reapplyOperation.clear();reapplyPreview.clear();
            try {if(historyLoaded)listHistory();if(!selectedBatch.empty())inspect(selectedBatch,selectedOrdinal,context);}
            catch(...) {
                const auto saved=reapplyReceipt;gateway->close();active=false;selected.clear();selectedBatch.clear();clearChanges();reapplyReceipt=saved;
                const auto savedOperation=saved.value("operation").toString();
                throw std::runtime_error(savedOperation.isEmpty()?"The screen could not update. Close and reopen the file before continuing.":ruleReapplyRefreshFailure(savedOperation).toStdString());
            }
        } else if(action=="cancel_import_destination") {preparedImport.reset();importDestination=false;
        } else if(action=="cancel_import_date") {dateImport.reset();importDateQuestion.clear();
        } else if(action=="import" || action=="confirm_import_date" || action=="confirm_import_destination") {
            std::string owned;
            statements::Index document;
            if(action=="import") {
                importTarget=a.value("account").toString();importDestination=false;importFeedback.clear();
                dateImport.reset();importDateQuestion.clear();
                QFile file(a.value("path").toString()); const QFileInfo info(file);
                if(!info.isFile() || !file.open(QIODevice::ReadOnly)) throw std::runtime_error("Cannot read statement file");
                if(file.size()>static_cast<qint64>(qif::max_file)) throw std::invalid_argument("Statement exceeds 64 MiB limit");
                QByteArray bytes;
                while(!file.atEnd()) {
                    context.checkpoint("Reading statement file");
                    auto chunk=file.read(64*1024);
                    if(chunk.isEmpty() && !file.atEnd()) throw std::runtime_error("Statement read failed");
                    bytes.append(chunk);
                    if(bytes.size()>static_cast<qsizetype>(qif::max_file)) throw std::invalid_argument("Statement exceeds 64 MiB limit");
                }
                if(file.error()!=QFileDevice::NoError || !file.atEnd()) throw std::runtime_error("Statement read failed or exceeded limit");
                if(bytes.size()>static_cast<qsizetype>(qif::max_file)) throw std::invalid_argument("Statement exceeds 64 MiB limit");
                const auto suffix=info.suffix().toLower().toStdString();
                const std::string requested=suffix=="qif"||suffix=="ofx"||suffix=="qfx"||suffix=="qbo"||suffix=="aso"?suffix:"";
                owned=bytes.toStdString();
                document=statements::inspect(owned,requested,[&]{context.checkpoint();});
                if(document.format=="qif" && (document.explicit_accounts || !document.categories.empty()) && (document.diagnostic || !document.admissible)) throw std::invalid_argument("Unsupported account section structure; no import was saved. The original file is unchanged.");
                if(!document.admissible) throw std::invalid_argument(document.refusal.empty()?"Statement exceeds a resource limit. The original file is unchanged.":document.refusal);
                if(!document.refusal.empty() || (document.format!="qif" && document.diagnostic)) throw std::invalid_argument(document.refusal.empty()?"Unsupported account section structure; no import was saved. The original file is unchanged.":document.refusal);
            } else if(action=="confirm_import_destination") {
                if(!preparedImport || !importDestination)throw std::logic_error("Choose a source file first");
                owned=preparedImport->bytes;document=preparedImport->document;importTarget=a.value("account").toString();
                if(importTarget.isEmpty())throw std::invalid_argument("Choose a destination account");
                importDestination=false;
            } else {
                if(!dateImport)throw std::logic_error("Choose a source file first");
                owned=dateImport->bytes;document=dateImport->document;
            }
            auto order=qif::DateOrder::dmy;
            if(action=="confirm_import_destination")order=preparedImport->profile;
            else if(document.format=="qif") {
                const auto inference=qif::infer_date_order(owned,[&]{context.checkpoint();});
                if(inference.conflicting)throw std::invalid_argument("This QIF file contains conflicting date orders. Correct the source dates and import again; no import was saved.");
                order=inference.order;
                if(inference.ambiguous) {
                    const auto profile=a.value("profile").toString();
                    if(profile!="DMY" && profile!="MDY") {
                        dateImport=PreparedImport{identity(),owned,document.format,document,order};
                        const auto example=text(inference.example);
                        importDateQuestion={{"example",example},{"dmy",QDate::fromString(text(qif::date(inference.example,qif::DateOrder::dmy)),Qt::ISODate).toString("d MMMM yyyy")},{"mdy",QDate::fromString(text(qif::date(inference.example,qif::DateOrder::mdy)),Qt::ISODate).toString("MMMM d, yyyy")}};
                        return;
                    }
                    order=profile=="DMY"?qif::DateOrder::dmy:qif::DateOrder::mdy;
                }
            }
            dateImport.reset();importDateQuestion.clear();if(action=="confirm_import_destination")preparedImport.reset();
            // A QIF file does not name a currency. iSpentIt uses an active account's currency. An empty code is not a bad currency in the file.
            if(document.format=="qif" && repo.accounts().empty()) throw std::invalid_argument("There is no active account. This statement file does not name a currency, so iSpentIt uses an active account's currency. Reactivate an account, then import the file again. Nothing was imported.");
            std::optional<std::int64_t> destination;
            const bool unnamed=document.accounts.size()<=1 && !document.explicit_accounts;
            if(document.accounts.size()==1 || unnamed) {
                auto identified=unnamed?std::optional<std::int64_t>{}:repo.resolve_account_name(document.accounts.front().name);
                if(document.format!="qif") {
                    // Bank account identity is a confirmed source mapping, not
                    // a transfer-name alias. Require one unambiguous destination.
                    const auto& incoming=document.accounts.front();std::set<std::int64_t> matches;
                    if(identified)matches.insert(*identified);
                    const auto previous=repo.account_selected()?repo.account().identity:0;
                    try {
                        for(const auto& group:repo.import_groups())if(group.state!=app::GroupState::aborted && !group.accounts.empty()) {
                            repo.select_account(group.accounts.front().account);
                            const auto old=statements::inspect(repo.evidence(group.accounts.front().batch),"",[&]{context.checkpoint();});
                            if(old.format=="qif")continue;
                            for(const auto& member:group.accounts)if(member.source_account<old.accounts.size()) {
                                const auto& source=old.accounts[member.source_account];
                                if(!incoming.account_number.empty() && source.account_number==incoming.account_number && source.institution_id==incoming.institution_id && source.account_type==incoming.account_type)matches.insert(member.account);
                            }
                        }
                    } catch(...) {if(previous)repo.select_account(previous);else repo.release_account_selection();throw;}
                    if(previous)repo.select_account(previous);else repo.release_account_selection();
                    identified=matches.size()==1?std::optional<std::int64_t>(*matches.begin()):std::nullopt;
                }
                if(importTarget.isEmpty())destination=identified;
                else if(unnamed || (identified && *identified==importTarget.toLongLong()))destination=importTarget.toLongLong();
            }
            if(unnamed && !destination) {
                preparedImport=PreparedImport{identity(),owned,document.format,document,order};importDestination=true;return;
            }
            if(!document.accounts.empty() && !document.diagnostic) {
                QVariantList nextPlan;
                const auto home=repo.accounts().empty()?std::string{}:repo.accounts().front().currency.code();
                for(std::size_t i=0;i<document.accounts.size();++i){
                    const auto& source=document.accounts[i];const Currency currency(document.format=="qif"?home:source.currency_code);
                    const auto parsed=statements::parse_mapped(owned,document,i,order,currency,[&]{context.checkpoint();});std::string oldest;
                    for(const auto& record:parsed.records)if(!record.date.empty()){try{const auto date=qif::date(record.date,order);if(oldest.empty() || date<oldest)oldest=date;}catch(const std::invalid_argument&) {}}
                    // Day before the earliest transaction, so the opening sorts before that day's rows. No valid date stays 1900-01-01. Year 0001 cannot move earlier.
                    const auto suggested=oldest.empty()?std::string("1900-01-01"):imports::shift_calendar_date(oldest,-1).value_or(oldest);
                    QString reported=source.reported_balance?text(*source.reported_balance):QString("Not supplied");bool offer_reported=source.reported_balance.has_value();
                    if(source.reported_balance){try{const auto amount=qif::amount(*source.reported_balance,currency);reported=money(amount,amountFormat);offer_reported=amount.units()!=0;}catch(const FinancialError&) {}catch(const std::invalid_argument&) {}}
                    nextPlan.push_back(QVariantMap{{"source",static_cast<int>(i)},{"name",text(source.name)},{"type",text(source.type)},{"reported",reported},{"offerReportedOpening",offer_reported},{"openingDate",dateText(suggested)},{"currency",text(currency.code())}});
                }
                preparedImport=PreparedImport{identity(),owned,document.format,document,order};preparedMappings.reset();importMappingArgs.clear();importPlan=std::move(nextPlan);
                if(destination)execute("map_import",{{"mappings",QVariantList{QVariantMap{{"source",0},{"account",QString::number(*destination)},{"create",false}}}}},context);
                return;
            }
            if(!destination)throw std::logic_error("No import destination was chosen");
            if(repo.account().identity!=*destination)execute("select_account",{{"id",QString::number(*destination)}},context);
            auto batch=repo.ingest_controlled(identity(),owned,order,context);
            if(batch.processing_incomplete){context.state.store(app::OperationContext::available);context.observeState();batch=repo.resume(batch.id,batch.revision,context);}
            observedSaved(diag::Code::prepare);
            const auto result=repo.import_result(batch.id);
            importFeedback=QString("Import: %1 added; %2 already present; %3 failed").arg(result.added+result.unresolved).arg(result.already_present).arg(result.failed);
            automaticReview({batch.id},context);
            projected=true; selected.clear();selectedBatch.clear();
            if(batch.count && !batch.processing_incomplete) inspect(batch.id,0,context);
            else selected={{"batch",text(batch.id)},{"editable",false},{"source",evidencePreview(owned)}};
        } else if(action=="cancel_import_mapping") {preparedImport.reset();preparedMappings.reset();importMappingArgs.clear();importPlan.clear();
        } else if(action=="map_import") {
            if(!preparedImport)throw std::logic_error("Choose a source file first");
            if(preparedMappings && importMappingArgs!=a.value("mappings").toList())throw std::logic_error("Retry the unchanged account mappings or cancel this mapping request");
            std::vector<app::ImportAccountMapping> mappings;auto next=repo.next_account_identity();
            for(const auto& value:a.value("mappings").toList()) {
                const auto item=value.toMap();const auto index=item.value("source").toUInt();
                if(index>=preparedImport->document.accounts.size())throw std::invalid_argument("Choose a valid source account");
                if(item.value("create").toBool()) {
                    if(next==INT64_MAX)throw std::overflow_error("Account identities exhausted");
                    mappings.push_back({index,next,app::AccountCreation{next,preparedImport->document.accounts[index].name,Currency(str(item.value("currency"))),str(item.value("date"))},item.contains("useReportedOpening")?std::optional<bool>{item.value("useReportedOpening").toBool()}:std::nullopt});++next;
                }else mappings.push_back({index,item.value("account").toString().toLongLong(),{}});
            }
            if(!preparedMappings){preparedMappings=mappings;importMappingArgs=a.value("mappings").toList();}
            std::optional<app::ImportGroup> saved;
            try{saved=repo.prepare_import_group(preparedImport->id,preparedImport->bytes,preparedImport->profile,*preparedMappings,context,preparedImport->label);}
            catch(...){const auto failure=std::current_exception();try{saved=repo.import_group_outcome(preparedImport->id);}catch(...){gateway->close();active=false;selected.clear();selectedBatch.clear();preparedImport.reset();preparedMappings.reset();importPlan.clear();throw std::runtime_error("Import capture outcome is uncertain. Reopen and inspect the account imports before retrying.");}if(!saved){preparedMappings.reset();std::rethrow_exception(failure);}}
            observedSaved(diag::Code::capture);
            auto group=*saved;
            preparedImport.reset();importPlan.clear();
            if(group.state==app::GroupState::aborted)throw std::runtime_error("This import was already aborted; choose the file again to start a new import.");
            accountViews.insert_or_assign(repo.account().identity,AccountView{filter,projected,sort,descending,selectedBatch,selectedOrdinal,selection,selectionAnchor,selectionFocus});
            try{repo.select_account(group.accounts.front().account);}catch(...){diagnosticPresentationFailed=true;gateway->close();active=false;selected.clear();selectedBatch.clear();throw std::runtime_error("Import source and accounts were saved, but selection failed. Reopen to remove incomplete preparation and import the file again.");}selected.clear();selectedBatch.clear();selection.clear();selectionAnchor.reset();selectionFocus.reset();filter.clear();projected=true;
            if(group.state==app::GroupState::captured){auto sealed=app::OperationContext::sealed;if(!context.state.compare_exchange_strong(sealed,app::OperationContext::available))throw std::logic_error("Invalid import cancellation gate");context.observeState();group=resumeGroup(group.id,context);}

            std::size_t added=0,present=0,failed=0;const auto selectedAccount=repo.account().identity;
            try {for(const auto& member:group.accounts){repo.select_account(member.account);const auto result=repo.import_result(member.batch);added+=result.added+result.unresolved;present+=result.already_present;failed+=result.failed;}}
            catch(...){repo.select_account(selectedAccount);throw;}
            repo.select_account(selectedAccount);
            importFeedback=QString("Import: %1 added; %2 already present; %3 failed").arg(added).arg(present).arg(failed);
            automaticReviewSource(group.id,context);
            if(!group.accounts.empty()){const auto batches=repo.batches();const auto b=std::find_if(batches.begin(),batches.end(),[&](const auto& b){return b.id==group.accounts.front().batch;});if(b!=batches.end() && b->count)inspect(b->id,0,context);}
        } else if(action=="resolve_import_categories") {
            std::vector<std::string> selectedNames;for(const auto& name:a.value("selected").toList())selectedNames.push_back(str(name));
            repo.resolve_import_categories(str(a.value("source")),selectedNames,context);observedSaved();
            if(!selectedBatch.empty())inspect(selectedBatch,selectedOrdinal,context);
            importFeedback="Imported categories applied.";
            automaticReviewSource(str(a.value("source")),context);
        } else if(action=="group_resolve_transfers") {
            try{repo.resolve_import_transfers(str(a.value("group")),context);}catch(...){const auto failure=std::current_exception();(void)durableGroup(str(a.value("group")));std::rethrow_exception(failure);}
            if(!selectedBatch.empty())inspect(selectedBatch,selectedOrdinal,context);
        } else if(action=="group_abort") {
            try{repo.abort_import_group(str(a.value("group")));}catch(...){const auto failure=std::current_exception();const auto saved=durableGroup(str(a.value("group")));if(!saved || saved->state!=app::GroupState::aborted)std::rethrow_exception(failure);repo.abort_import_group(saved->id);}selected.clear();selectedBatch.clear();selection.clear();selectionAnchor.reset();selectionFocus.reset();filter.clear();projected=true;
        } else if(action=="resume") {
            for(const auto& group:repo.import_groups())for(const auto& member:group.accounts)if(member.batch==str(a.value("batch"))){resumeGroup(group.id,context);automaticReviewSource(group.id,context);projected=true;selected.clear();selectedBatch.clear();if(repo.parsed_source(member.batch).records.size())inspect(member.batch,0,context);return;}

            const auto batch=repo.resume(str(a.value("batch")),a.value("revision").toLongLong(),context);
            automaticReview({batch.id},context);
            projected=true;selected.clear();selectedBatch.clear();
            if(batch.count && !batch.processing_incomplete)inspect(batch.id,0,context);
        } else if(action=="evidence") {
            const auto id=str(a.value("batch"));
            if(a.contains("account")){
                AccountRestore account(repo);
                account.select(a.value("account").toLongLong());
                const auto ordinal=a.value("ordinal",-1).toInt();
                reviewSource=evidencePreview(ordinal<0?repo.evidence(id):repo.record_evidence({id,static_cast<std::size_t>(ordinal)}));
                account.restore();
            } else {
                selectedBatch.clear();selected={{"batch",a.value("batch")},{"editable",false},{"source",evidencePreview(repo.evidence(id))}};
            }
        } else if(action=="select") {
            if(!cachedView)throw std::invalid_argument("No ledger is available for selection");
            if(a.contains("mode")) {
                const auto mode=a.value("mode").toString();
                if(mode!="all" && mode!="none")throw std::invalid_argument("Unknown selection action");
                std::set<imports::Occurrence> next;std::optional<imports::Occurrence> first;
                if(mode=="all")for(const auto index:cachedView->order) {
                    const auto& id=cachedView->rows[index].identity;
                    if(id.batch.empty())continue; // Opening Balance is not a transaction.
                    if(!first)first=id;
                    next.insert(id);
                }
                selection=std::move(next);
                if(!selectionFocus || !selection.contains(*selectionFocus))selectionFocus=first;
                selectionAnchor=selectionFocus;
                return;
            }
            const int index=a.value("row",-1).toInt();
            if(index<0 || static_cast<std::size_t>(index)>=cachedView->order.size())throw std::invalid_argument("Selection row is unavailable");
            const auto id=cachedView->rows[cachedView->order[static_cast<std::size_t>(index)]].identity;
            auto next=a.value("firstSearchSelection").toBool()?std::set<imports::Occurrence>{}:selection;
            if(a.value("range").toBool() && selectionAnchor){
                std::size_t anchor=static_cast<std::size_t>(index);
                for(std::size_t i=0;i<cachedView->order.size();++i)if(cachedView->rows[cachedView->order[i]].identity==*selectionAnchor){anchor=i;break;}
                const auto first=std::min(anchor,static_cast<std::size_t>(index)),last=std::max(anchor,static_cast<std::size_t>(index));
                if(!a.value("toggle").toBool())next.clear();
                for(auto i=first;i<=last;++i)next.insert(cachedView->rows[cachedView->order[i]].identity);
            } else {
                if(a.value("toggle").toBool()){if(!next.erase(id))next.insert(id);}
                else {next.clear();next.insert(id);}
            }
            selection=std::move(next);selectionFocus=id;if(!a.value("range").toBool())selectionAnchor=id;
        } else if(action=="inspect") {inspect(str(a.value("batch")),a.value("ordinal").toUInt(),context);selection={{selectedBatch,selectedOrdinal}};selectionAnchor=imports::Occurrence{selectedBatch,selectedOrdinal};selectionFocus=selectionAnchor;}
        else if(action=="preview_deletion") {
            app::LedgerSelectionEdit request;request.action=app::LedgerSelectionAction::remove;
            request.account=a.value("account").toString().toLongLong();request.generation=a.value("generation").toString().toLongLong();
            for(const auto& value:a.value("selected").toList()){const auto row=value.toMap();request.selected.push_back({str(row.value("batch")),static_cast<std::size_t>(row.value("ordinal").toUInt())});}
            if(reportLedgerActive){reportSelectionAccount(std::set<imports::Occurrence>(request.selected.begin(),request.selected.end()));request.account=repo.account().identity;}
            const auto describe=[&](const app::DeletionPreview& preview){
                QStringList lines;
                for(const auto& impact:preview.accounts){
                    const auto delta=text(impact.change.currency().code())+" "+money(impact.change,amountFormat);
                    auto line=text(impact.name)+": ";
                    if(!preview.links)line+="delete "+QString::number(impact.removed)+", change "+QString::number(impact.changed)+". ";
                    line+=impact.change.units()==0?"Balance stays the same.":"Balance change "+delta;
                    lines.push_back(line);
                }
                return lines.join("\n");
            };
            const auto preview=repo.preview_deletion(request,context);
            std::size_t removed=0;for(const auto& impact:preview.accounts)removed+=impact.removed;
            deletionPreview={{"links",static_cast<int>(preview.links)},{"skipped",static_cast<int>(preview.skipped)},{"removed",static_cast<int>(removed)},{"keep",describe(preview)}};
            if(preview.counterpart){
                const auto& other=*preview.counterpart;
                request.delete_counterparts=true;
                deletionPreview["both"]=describe(repo.preview_deletion(request,context));
                deletionPreview["otherAccount"]=text(other.account);
                deletionPreview["otherPayee"]=text(other.payee);
                deletionPreview["otherDate"]=dateText(other.date);
                deletionPreview["otherAmount"]=text(other.amount.currency().code())+" "+money(other.amount,amountFormat);
                deletionPreview["otherCategory"]=other.category.empty()?QString("Uncategorized"):
                    "Transfer destination: "+text(qif::transfer_destination(other.category).value_or(other.category));
                deletionPreview["otherImported"]=other.imported;
            }
        }
        else if(action=="rename_payee_selection" || action=="set_memo_selection" || action=="restore_imported_selection" || action=="delete_selection") {
            app::LedgerSelectionEdit request;
            request.action=action=="delete_selection"?app::LedgerSelectionAction::remove:action=="rename_payee_selection"?app::LedgerSelectionAction::rename_payee:action=="set_memo_selection"?app::LedgerSelectionAction::set_memo:app::LedgerSelectionAction::restore_imported;
            request.account=a.value("account").toString().toLongLong();request.generation=a.value("generation").toString().toLongLong();
            request.payee=str(a.value("payee"));request.memo=str(a.value("memo"));request.overwrite_memo=a.value("overwriteMemo").toBool();request.delete_counterparts=a.value("deleteCounterparts").toBool();
            request.keep_counterpart=a.value("keepCounterpart").toBool();
            for(const auto& value:a.value("selected").toList()){const auto row=value.toMap();request.selected.push_back({str(row.value("batch")),static_cast<std::size_t>(row.value("ordinal").toUInt())});}
            if(reportLedgerActive){
                const auto ids=std::set<imports::Occurrence>(request.selected.begin(),request.selected.end());
                if(action=="restore_imported_selection" || action=="delete_selection")reportSelectionAccount(ids);
                else reportRequireMembers(ids);
                request.account=repo.account().identity;
            }
            const auto operation=identity();
            try {ledgerUpdate=repo.edit_transactions(operation,request,context).ledger_update;}
            catch(...) {const auto failure=std::current_exception();std::optional<app::ReviewReceipt> outcome;
                try {outcome=repo.review_outcome(operation);}catch(...){throw app::OperationOutcomeUnknown();}
                if(!outcome)std::rethrow_exception(failure);
            }
            observedSaved();
            const auto inspected=selectedBatch.empty()?request.selected.front():imports::Occurrence{selectedBatch,selectedOrdinal};
            selection=std::set<imports::Occurrence>(request.selected.begin(),request.selected.end());
            if(action=="delete_selection") {selection.clear();selectionFocus.reset();selectionAnchor.reset();selected.clear();selectedBatch.clear();selectedCommittedToken.reset();}
            else try {inspect(inspected.batch,inspected.ordinal,context);if(historyLoaded)listHistory();}
            catch(...) {gateway->close();active=false;selected.clear();selectedBatch.clear();throw std::runtime_error("Changes were saved, but the view could not update. Reopen the file and check the transactions before trying again.");}
        }
        else if(action=="accept_edit") {
            if(!selectedCommittedToken || !selected.value("canCorrect").toBool())throw std::logic_error("This transaction cannot be edited");
            const auto entry=repo.committed_entry({selectedBatch,selectedOrdinal});
            acceptEdit(editedDraft(a,entry.current.draft.transaction.original_imported_amount(),repo,&entry.current.draft,&entry.source,amountFormat),context);
        }
        else if(action=="begin_manual") {
            if(repo.account().archived)throw std::logic_error("Choose an active account");
            if(newManual)throw std::logic_error("Finish the new transaction first");
            auto date=QDate::currentDate().toString(Qt::ISODate).toStdString();
            if(selectionFocus && selection.contains(*selectionFocus))for(const auto& r:repo.current_ledger())if(r.identity==*selectionFocus){date=r.draft.date;break;}
            Money zero(0,repo.account().currency);Allocation only{"","",zero,{},"manual-d-0-0"};only.category_owner=only.memo_owner=FieldOwnership::manual;
            newManual=imports::DraftRow{date,"","",Transaction::manual(zero,{only}),FieldOwnership::manual,FieldOwnership::manual};
            newManualId="manual-"+identity();selectedBatch=newManualId;selectedOrdinal=0;selectedCommittedToken.reset();
            selected={{"batch",text(newManualId)},{"ordinal",0},{"editable",true},{"manual",true},{"newManual",true},{"hasImportedOriginal",false},{"draft",draft(*newManual,categoryById,dateFormat,amountFormat)}};
            selection={{newManualId,0}};selectionFocus=imports::Occurrence{newManualId,0};selectionAnchor=selectionFocus;invalidate();
        }
        else if(action=="cancel_manual") {
            newManual.reset();newManualId.clear();selected.clear();selectedBatch.clear();selection.clear();selectionFocus.reset();selectionAnchor.reset();invalidate();
        }
        else if(action=="save_manual") {
            if(!newManual)throw std::logic_error("No new transaction to save");
            const auto edit=editedDraft(a,{},repo,&*newManual,nullptr,amountFormat);
            auto destinations=transferDestinations(a);
            std::erase_if(destinations,[](const auto& pair){return pair.second==0;});
            const imports::Occurrence id{newManualId,0};
            try {repo.create_manual(newManualId,edit,destinations);}
            catch(...) {const auto failure=std::current_exception();bool saved=false;try{saved=repo.manual_outcome(newManualId);}catch(...){throw app::OperationOutcomeUnknown();}if(!saved)std::rethrow_exception(failure);}
            observedSaved();
            newManual.reset();newManualId.clear();revealManual=id;selection={id};selectionFocus=id;selectionAnchor=id;
            inspect(id.batch,id.ordinal,context);
        }
        else if(action=="save") {
            if(selectedBatch.empty()) throw std::logic_error("Select a draft first");
            if(a.value("confirmManualTransfer").toBool()){
                auto pending=std::exchange(pendingManualTransferEdit,std::nullopt);
                if(!pending || pending->id!=imports::Occurrence{selectedBatch,selectedOrdinal} || pending->revision!=selectedRevision)
                    throw std::logic_error("The transfer changed. Review the edit again before saving.");
                acceptEdit(pending->draft,context,pending->request);
                return;
            }
            auto row=repo.row({selectedBatch,selectedOrdinal});
            if(a.value("dateOnly").toBool()){
                if(!row.draft || !selected.value("transferDateEditable").toBool())throw std::logic_error("This transfer date is locked.");
                auto edit=*row.draft;
                edit.date=str(a.value("date"));
                acceptEdit(edit,context);
                return;
            }
            if(!row.draft && !row.source.repairable) throw std::invalid_argument("This record cannot be repaired");
            const auto edit=editedDraft(a,row.source.original_amount,repo,row.draft?&*row.draft:nullptr,&row.source,amountFormat);
            if(row.draft && selected.value("manualTransferEditable").toBool()){
                app::ManualTransferEdit request{transferDestinations(a),{}};
                acceptEdit(edit,context,std::move(request));
            }
            else if(row.draft)acceptEdit(edit,context);
            else {repo.save({selectedBatch,selectedOrdinal},selectedRevision,edit);observedSaved();inspect(selectedBatch,selectedOrdinal,context);}
        } else if(action=="decide") {
            imports::Decision decision{imports::Disposition::include,{}};
            if(a.value("duplicate").toBool()) decision={imports::Disposition::duplicate,imports::Occurrence{str(a.value("batch")),a.value("ordinal").toUInt()}};
            repo.decide({selectedBatch,selectedOrdinal},selectedRevision,decision);observedSaved();inspect(selectedBatch,selectedOrdinal,context);
        } else if(action=="opening") {
            const auto acct=repo.account();repo.opening(acct.revision,str(a.value("date")),evaluate_amount(str(a.value("amount")),acct.currency,amountFormat));observedSaved();
            if(!selectedBatch.empty()) inspect(selectedBatch,selectedOrdinal,context);
        } else if(action=="commit") {
            const auto operation="accept-"+str(QUuid::createUuid().toString(QUuid::WithoutBraces));
            std::optional<app::AcceptanceReceipt> result;
            try {result=repo.accept_all(operation,a.value("ignoreWarnings").toBool(),bankMatchOptionalAccounts);}
            catch(...) {
                const auto failure=std::current_exception();
                try {result=repo.acceptance_outcome(operation);}
                catch(...) {gateway->close();active=false;selected.clear();receipt.clear();selectedBatch.clear();throw std::runtime_error("iSpentIt could not confirm whether the transactions were accepted. Reopen the file and check them before trying again.");}
                if(!result)std::rethrow_exception(failure);
            }
            receipt={{"operation",text(result->operation)},{"summary",QString("Accepted %1 new transactions across all accounts. %2 import problems remain.").arg(result->transactions).arg(result->failed_records)}};observedSaved();
            if(!selectedBatch.empty())inspect(selectedBatch,selectedOrdinal,context);
        } else if(action=="preview_import_undo") {
            importUndoPreview.clear();
            const auto source=str(a.value("source"));const auto preview=repo.review_import_undo(source);
            QVariantList accounts;for(const auto id:preview.affected_accounts)accounts.push_back(QString::number(id));
            importUndoPreview={{"source",text(source)},{"token",QString::number(preview.token)},{"transactions",static_cast<qlonglong>(preview.transactions)},{"failures",static_cast<qlonglong>(preview.failures)},{"accounts",accounts}};
        } else if(action=="undo_import") {
            diagnosticUnchanged=true;
            const auto source=str(a.value("source"));
            if(importUndoPreview.value("source").toString()!=text(source) || importUndoPreview.value("token")!=a.value("token"))throw std::logic_error("Review this import before undoing it.");
            const auto operation="undo-import-"+identity();std::optional<app::RollbackReceipt> result;
            diagnosticUnchanged=false;
            try{result=repo.undo_import(operation,source,a.value("token").toString().toLongLong());}
            catch(...){const auto failure=std::current_exception();try{result=repo.import_undo_outcome(operation,source);}catch(...){gateway->close();active=false;selected.clear();selectedBatch.clear();throw std::runtime_error("iSpentIt could not confirm whether the import was undone. Reopen the file and check the transactions before trying again.");}if(!result){diagnosticUnchanged=true;std::rethrow_exception(failure);}}
            observedSaved();importUndoPreview.clear();selected.clear();selectedBatch.clear();selection.clear();selectionAnchor.reset();selectionFocus.reset();
            receipt={{"operation",text(result->operation)},{"summary",QString("Import undone. Removed %1 new transactions and %2 import problems.").arg(result->transactions).arg(result->failures)}};
        } else if(action=="discard") {
            if(!a.contains("token"))throw std::logic_error("Review account rollback first");
            const auto operation="rollback-"+identity();std::optional<app::RollbackReceipt> result;
            try{result=repo.rollback_account(operation,a.value("token").toString().toLongLong());}
            catch(...){const auto failure=std::current_exception();try{result=repo.rollback_outcome(operation);}catch(...){gateway->close();active=false;selected.clear();selectedBatch.clear();throw std::runtime_error("Rollback outcome is uncertain. Reopen the file before retrying.");}if(!result)std::rethrow_exception(failure);}
            observedSaved();selected.clear();selectedBatch.clear();selection.clear();selectionAnchor.reset();selectionFocus.reset();
            receipt={{"operation",text(result->operation)},{"summary",QString("Discarded %1 new transactions and %2 import problems.").arg(result->transactions).arg(result->failures)}};
        } else if(action=="query") {
            // Validate and evaluate before publishing the new query state. A bad
            // query must not enter the generic document-refresh failure path.
            app::LedgerSearch validate(str(a.value("filter")),QDate::currentDate().year(),dateFormat);
            const auto oldFilter=filter;const auto oldSort=sort;const auto oldDescending=descending,oldProjected=projected;
            const auto oldView=cachedView;auto oldLedger=std::move(cachedLedger);
            const auto oldSelected=selected;const auto oldBatch=selectedBatch;const auto oldOrdinal=selectedOrdinal;
            const auto oldSelection=selection;const auto oldAnchor=selectionAnchor,oldFocus=selectionFocus;
            try {
            cachedLedger=oldLedger;
            if(a.contains("restoreSelectionIds")){
                const auto ids=a.value("restoreSelectionIds").toList();selection.clear();
                for(const auto& value:ids){const auto id=value.toMap();selection.insert({str(id.value("batch")),id.value("ordinal").toUInt()});}
                selectionAnchor=selection.empty()?std::optional<imports::Occurrence>{}:*selection.begin();
                selectionFocus=selectionAnchor;
            }
            if(a.contains("restoreSelection")) {
                const auto restore=a.value("restoreSelection").toMap();
                if(restore.contains("ordinal")) inspect(str(restore.value("batch")),restore.value("ordinal").toUInt(),context);
                else {selected.clear();selectedBatch.clear();selectedOrdinal=0;}
            }
            const auto nextProjected=a.value("projected",true).toBool();
            if(projected!=nextProjected) cachedLedger.reset();
            cachedView.reset();
            filter=a.value("filter").toString();sort=a.value("sort",0).toInt();descending=a.value("descending",false).toBool();projected=nextProjected;
            if(sort<0 || sort>6 || (sort==6 && !reportLedgerActive))throw std::invalid_argument("Choose a valid ledger sort column.");
            (void)snapshot(&context);
            if(!reportLedgerActive && (sort!=oldSort || descending!=oldDescending))saveAccountSort();
            } catch(...) {
                filter=oldFilter;sort=oldSort;descending=oldDescending;projected=oldProjected;cachedView=oldView;cachedLedger=std::move(oldLedger);
                selected=oldSelected;selectedBatch=oldBatch;selectedOrdinal=oldOrdinal;
                selection=oldSelection;selectionAnchor=oldAnchor;selectionFocus=oldFocus;
                throw;
            }
        } else if(action=="rules_load" || action=="rules_discard" || action=="rules_save" || action=="rules_preview" || action=="rules_apply" || action=="rules_account_apply" || action=="rules_account_undo" || action=="rules_prefill") {
            if(!repo.rules_supported()) throw std::invalid_argument("Rules are not enabled for this dataset");
            auto closeUnknown=[&](const char* message){gateway->close();active=false;selected.clear();selectedBatch.clear();clearChanges();throw std::runtime_error(message);};
            auto refreshFailed=[&](const QString& sentence){diagnosticPresentationFailed=true;const auto saved=ruleReceipt;gateway->close();active=false;selected.clear();selectedBatch.clear();clearChanges();ruleReceipt=saved;throw std::runtime_error(sentence.toStdString());};
            const auto images=[&]{
                const auto rows=a.value("rules").toList();
                if(rows.size()>static_cast<qsizetype>(rules::EvaluationLimits::rules))
                    throw std::invalid_argument("This file can hold up to "+std::to_string(rules::EvaluationLimits::rules)+" rules.");
                std::vector<app::RuleDefinitionImage> ordered;for(const auto& value:rows) ordered.push_back(imageFrom(value.toMap()));return ordered;
            };
            if(action=="rules_load" || action=="rules_discard") {loadRules();if(action=="rules_discard"){rulePreview.clear();preparedApply.reset();preparedAccountApply.reset();}}
            else if(action=="rules_prefill") {
                if(selectedBatch.empty()) throw std::logic_error("Select a record first");
                auto row=repo.row({selectedBatch,selectedOrdinal});
                const auto kind=a.value("kind").toString();
                std::string source;auto scope=rules::Scope::transaction;auto inputField=rules::InputField::payee;
                if(kind=="payee") {source=row.source.payee;if(a.contains("allocation"))scope=rules::Scope::split;}
                else if(kind=="memo") {
                    const auto index=a.value("allocation").toInt();
                    std::optional<imports::DraftRow> committedDraft;
                    const imports::DraftRow* current=row.draft?&*row.draft:nullptr;
                    if(selected.value("committed").toBool()){committedDraft=repo.committed_entry({selectedBatch,selectedOrdinal}).current.draft;current=&*committedDraft;}
                    std::optional<std::size_t> sourceOrdinal;
                    if(current && index>=0 && static_cast<std::size_t>(index)<current->transaction.allocations().size())sourceOrdinal=current->transaction.allocations()[static_cast<std::size_t>(index)].source_ordinal;
                    else if(!current && row.source.repairable && index>=0 && static_cast<std::size_t>(index)<row.source.source_allocation_fields.size())sourceOrdinal=static_cast<std::size_t>(index);
                    if(!sourceOrdinal || *sourceOrdinal>=row.source.source_allocation_fields.size())throw std::invalid_argument("Rules require an imported split");
                    const auto ordinal=*sourceOrdinal;
                    source=row.source.source_allocation_fields[ordinal].memo;scope=rules::Scope::split;inputField=rules::InputField::memo;
                } else throw std::invalid_argument("Unknown rule source");
                app::RuleDefinitionImage rule;rule.identity=identity();rule.enabled=true;rule.scope=scope;rule.input=inputField;rule.expression=app::quoted_field_pattern(source);
                std::optional<imports::DraftRow> current=row.draft;
                if(selected.value("committed").toBool())current=repo.committed_entry({selectedBatch,selectedOrdinal}).current.draft;
                rule.label=source.empty()?"New rule":source;
                if(current) {
                    const auto& allocations=current->transaction.allocations();
                    const auto index=a.contains("allocation")?a.value("allocation").toInt():(allocations.size()==1?0:-1);
                    if(a.contains("allocation") && (index<0 || static_cast<std::size_t>(index)>=allocations.size() || !allocations[static_cast<std::size_t>(index)].source_ordinal))throw std::invalid_argument("Choose an imported split for this rule.");
                    if(index>=0 && static_cast<std::size_t>(index)<allocations.size()) {
                        const auto& allocation=allocations[static_cast<std::size_t>(index)];
                        if(!repo.resolve_account_name(allocation.category) && allocation.category_binding)rule.actions.category=allocation.category_binding->identity;
                    }
                }
                rulePrefill=ruleMap(rule);
            } else if(action=="rules_preview") {
                preparedApply.reset();preparedAccountApply.reset();rulePreview.clear();ruleApplyOperation.clear();
                if(qEnvironmentVariableIsSet("ISPENTIT_RULE_CANCEL_WINDOW"))
                    for(int i=0;i<200 && context.state.load()==app::OperationContext::available;++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
                app::RulePreviewRequest request;
                request.batch=str(a.value("batch"));
                request.batch_revision=a.value("batchRevision").toString().isEmpty()?-1:a.value("batchRevision").toString().toLongLong();
                request.replace_manual=a.value("replaceManual").toBool();
                request.single_rule=a.value("singleRule").toBool();
                request.matches_only=true;
                request.account_scope=a.value("accountScope").toBool();
                request.all_accounts=a.value("allAccounts").toBool();
                request.new_only=a.value("newOnly").toBool();
                request.saved_rule=str(a.value("rule"));
                if(a.contains("editorPosition")) {
                    bool valid=false;
                    const auto position=a.value("editorPosition").toInt(&valid);
                    if(!valid || position<0) throw std::invalid_argument("Choose a valid rule position.");
                    request.editor_position=static_cast<std::size_t>(position);
                }
                std::optional<std::vector<app::RuleDefinitionImage>> editor;
                if(a.value("unsaved").toBool()) editor=images();
                request.editor=editor;
                const auto result=repo.preview_pending_rules(request,context);
                if(result.unsaved_rules) {preparedApply.reset();preparedAccountApply.reset();}
                else if(request.account_scope) {ruleApplyOperation=identity();preparedAccountApply=result.account_request;}
                else {
                    if(ruleApplyOperation.empty()) ruleApplyOperation=identity();
                    preparedApply=app::RuleApplyRequest{result.batch,result.batch_revision,result.ruleset_revision,result.catalog_revision,result.replace_manual};
                }
                publishPreview(result,request.single_rule);
                rulePreview["accountScope"]=request.account_scope;rulePreview["newOnly"]=request.new_only;rulePreview["rule"]=text(request.saved_rule);
                rulePreview["label"]=request.account_scope||request.all_accounts?(request.single_rule?"This rule":"All enabled rules")+QString(request.new_only?" · new transactions only":request.all_accounts?" · all transactions in all accounts":" · all transactions in this account"):rulePreview.value("label").toString();
            } else if(action=="rules_save") {
                ruleReceipt.clear();
                if(!rulesLoaded) loadRules();
                const auto expected=ruleRevision;
                const auto operation=identity();
                if(a.value("apply").toBool()) {
                    app::AccountRuleRequest request{a.value("allAccounts").toBool()?0:repo.account().identity,repo.ledger_edit_generation(),expected,repo.category_catalog().revision,a.value("newOnly").toBool(),false,str(a.value("rule")),a.value("allAccounts").toBool()};
                    try {ledgerUpdate=repo.save_and_apply_rules(operation,{images()},expected,request,context).ledger_update;}
                    catch(...) {const auto failure=std::current_exception();std::optional<app::ReviewReceipt> saved;
                        try{saved=repo.review_outcome(operation);}catch(...){closeUnknown("Reopen the file and check the rule and transactions before retrying.");}
                        if(!saved)std::rethrow_exception(failure);
                    }
                    observedSaved();ruleReceipt={{"operation",text(operation)},{"unchanged",false},{"summary",a.value("allAccounts").toBool()?"Rule saved and applied in all accounts. Undo reverses the transaction changes; the saved rule remains.":"Rule saved and applied. Undo reverses the transaction changes; the saved rule remains."}};
                    rulePreview.clear();preparedApply.reset();preparedAccountApply.reset();ruleApplyOperation.clear();
                    try {loadRules();if(!selectedBatch.empty())inspect(selectedBatch,selectedOrdinal,context);}
                    catch(...){refreshFailed("The rule and its application were saved, but the view could not update. Reopen the file before continuing.");}
                    return;
                }
                std::optional<app::RuleSaveReceipt> result;
                try {result=repo.save_rules(operation,{images()},expected,context);}
                catch(...) {
                    const auto failure=std::current_exception();
                    try {result=repo.rule_save_outcome(operation);}
                    catch(...) {closeUnknown("Rule save outcome is uncertain. Reopen the file and inspect rule history before retrying.");}
                    if(!result) std::rethrow_exception(failure);
                }
                if(result->unchanged)diagnosticUnchanged=true;else observedSaved();
                ruleReceipt=result->unchanged?QVariantMap{{"operation",QString()},{"unchanged",true},{"summary","Rules unchanged"}}
                    :QVariantMap{{"operation",text(result->operation)},{"unchanged",false},{"summary","Rules saved"}};
                rulePreview.clear();preparedApply.reset();preparedAccountApply.reset();ruleApplyOperation.clear();
                try {
                    if(qEnvironmentVariableIsSet("ISPENTIT_RULE_REFRESH_FAIL")) throw std::runtime_error("refresh");
                    loadRules();if(!selectedBatch.empty()) inspect(selectedBatch,selectedOrdinal,context);
                } catch(...) {const auto saved=ruleReceipt.value("operation").toString();refreshFailed(saved.isEmpty()?QString("The screen could not update. Close and reopen the file before continuing."):ruleSaveRefreshFailure(saved));}
            } else if(action=="rules_account_apply" || action=="rules_account_undo") {
                const bool undo=action=="rules_account_undo";
                if(!undo && (!preparedAccountApply || str(a.value("preview"))!=ruleApplyOperation))throw std::logic_error("Preview these rules again before applying.");
                const auto operation=undo?identity():ruleApplyOperation;
                app::ReviewReceipt result;
                const auto changed=rulePreview.value("changed").toInt();
                try {result=undo?repo.undo_account_rules(operation):repo.apply_account_rules(operation,*preparedAccountApply,context);}
                catch(...) {
                    const auto failure=std::current_exception();std::optional<app::ReviewReceipt> outcome;
                    try {outcome=repo.review_outcome(operation);}catch(...){closeUnknown("Rule application outcome is uncertain. Reopen and check the transactions before retrying.");}
                    if(!outcome){preparedAccountApply.reset();rulePreview.clear();ruleApplyOperation.clear();std::rethrow_exception(failure);}result=*outcome;
                }
                ledgerUpdate=std::move(result.ledger_update);
                if(result.operation.empty())diagnosticUnchanged=true;else observedSaved();
                const auto where=preparedAccountApply && preparedAccountApply->all_accounts?QString(" in all accounts"):QString();
                ruleReceipt={{"operation",text(result.operation)},{"summary",undo?QString("Rule application undone."):QString("%1 transaction%2 updated%3.").arg(changed).arg(changed==1?"":"s").arg(where)}};
                preparedAccountApply.reset();rulePreview.clear();ruleApplyOperation.clear();
                try {if(qEnvironmentVariableIsSet("ISPENTIT_RULE_REFRESH_FAIL"))throw std::runtime_error("refresh");if(historyLoaded)listHistory();if(!selectedBatch.empty())inspect(selectedBatch,selectedOrdinal,context);}
                catch(...) {refreshFailed(ruleApplyRefreshFailure(text(result.operation)));}
            } else if(action=="rules_apply") {
                ruleReceipt.clear();
                if(!preparedApply || ruleApplyOperation.empty()) throw std::logic_error("Review a saved rules preview first");
                const auto request=*preparedApply;
                if(str(a.value("batch"))!=request.batch || a.value("batchRevision").toString()!=QString::number(request.batch_revision) || a.value("rulesetRevision").toString()!=QString::number(request.ruleset_revision) || a.value("catalogRevision").toString()!=QString::number(request.catalog_revision) || a.value("replaceManual").toBool()!=request.replace_manual)
                    throw std::invalid_argument("Rules, categories, or the import changed; refresh before applying");
                const auto operation=ruleApplyOperation;
                std::optional<app::RuleApplyReceipt> result;
                try {result=repo.apply_pending_rules(operation,request,context);}
                catch(...) {
                    const auto failure=std::current_exception();
                    try {result=repo.rule_apply_outcome(operation);}
                    catch(...) {closeUnknown("Rule application outcome is uncertain. Reopen the file and check the new transactions before retrying.");}
                    if(!result) {ruleApplyOperation.clear();preparedApply.reset();preparedAccountApply.reset();rulePreview.clear();std::rethrow_exception(failure);}
                }
                if(result->operation.empty())diagnosticUnchanged=true;else observedSaved();
                ruleReceipt=result->operation.empty()?QVariantMap{{"operation",QString()},{"summary","No pending drafts were changed"}}
                    :QVariantMap{{"operation",text(result->operation)},{"summary","Rule application "+text(result->operation)+" changed "+QString::number(result->changed)+" draft(s)"}};
                rulePreview.clear();preparedApply.reset();preparedAccountApply.reset();ruleApplyOperation.clear();
                try {
                    if(qEnvironmentVariableIsSet("ISPENTIT_RULE_REFRESH_FAIL")) throw std::runtime_error("refresh");
                    if(!selectedBatch.empty()) inspect(selectedBatch,selectedOrdinal,context);
                } catch(...) {const auto saved=ruleReceipt.value("operation").toString();refreshFailed(saved.isEmpty()?QString("The screen could not update. Close and reopen the file before continuing."):ruleApplyRefreshFailure(saved));}
            }
        }
        else throw std::invalid_argument("Unknown application command");
    }
};
ImportModel::ImportModel(std::unique_ptr<app::DocumentGateway> gateway,QObject* parent):QAbstractListModel(parent),worker_(std::make_shared<Worker>(std::move(gateway))) {
    // SQLCipher verification under ASan exceeds macOS's small default worker stack.
    // Reserve a bounded stack for the single document worker in every build.
    rememberWindowPosition_=QSettings().value("Window/rememberPosition",false).toBool();
    pool_.setStackSize(4 * 1024 * 1024);
    pool_.setMaxThreadCount(1); state_={{"active",false},{"path",QSettings().value("datasetPath",suggestedPath())},{"startup",QSettings().contains("datasetPath")}};
}
namespace {
QString absoluteLaunchPath(const QString& path) {
    if(path.isEmpty()) return {};
    return QFileInfo(path).absoluteFilePath();
}
bool statementExtension(const QString& path) {
    const auto suffix=QFileInfo(path).suffix().toLower();
    return suffix==QLatin1String("qif") || suffix==QLatin1String("ofx") || suffix==QLatin1String("qfx") || suffix==QLatin1String("qbo") || suffix==QLatin1String("aso");
}
QString oneStatementMessage() { return QStringLiteral("iSpentIt imports one statement at a time."); }
QString statementRefusalText(const QString& reason) {
    if(reason==QLatin1String("busy")) return QStringLiteral("Wait until the current action finishes, then import this statement again.");
    if(reason==QLatin1String("several")) return oneStatementMessage();
    if(reason==QLatin1String("archived")) return QStringLiteral("This account is archived. Reactivate it before importing.");
    if(reason==QLatin1String("type")) return QStringLiteral("iSpentIt imports QIF, OFX, QFX, QBO, and ASO statements.");
    return {};
}
struct ParsedLaunch { QString document; QString statement; QString error; };
ParsedLaunch parseLaunchArguments(const QStringList& arguments) {
    ParsedLaunch parsed;
    QString found;
    bool foundStatement=false;
    for(int i=1;i<arguments.size();++i) {
        const auto arg=arguments.at(i);
        if(arg=="--diagnostics" || arg=="--smoke" || arg=="--smoke-create") continue;
        if(arg.startsWith('-')) { parsed.error=QStringLiteral("iSpentIt does not recognize that command."); return parsed; }
        if(arg.isEmpty()) continue;
        const auto path=QFileInfo(arg).absoluteFilePath();
        const bool statement=statementExtension(path);
        if(!found.isEmpty()) {
            parsed.error=(foundStatement || statement) ? oneStatementMessage() : QStringLiteral("Open one iSpentIt file at a time.");
            return parsed;
        }
        found=path;
        foundStatement=statement;
    }
    if(foundStatement) parsed.statement=found;
    else parsed.document=found;
    return parsed;
}
}
QString ImportModel::launchDocumentPath(const QStringList& arguments, QString* error) {
    const auto parsed=parseLaunchArguments(arguments);
    if(error) *error=parsed.error;
    return parsed.error.isEmpty()?parsed.document:QString();
}
QString ImportModel::launchStatementPath(const QStringList& arguments, QString* error) {
    const auto parsed=parseLaunchArguments(arguments);
    if(error) *error=parsed.error;
    return parsed.error.isEmpty()?parsed.statement:QString();
}
void ImportModel::setLaunchDocument(const QString& path) {
    const auto absolute=absoluteLaunchPath(path);
    state_["path"]=absolute;
    state_["startup"]=true;
    pendingLaunchPath_=absolute;
    emit changed();
}
void ImportModel::holdLaunch() {
    if(launchHeld_) return;
    launchHeld_=true;
    emit launchHeldChanged();
}
void ImportModel::releaseLaunchHold() {
    if(!launchHeld_) return;
    launchHeld_=false;
    emit launchHeldChanged();
    emit launchSettled();
}
ImportModel::LaunchDelivery ImportModel::deliverLaunchDocument(const QString& requested) {
    const auto path=absoluteLaunchPath(requested);
    if(path.isEmpty()) return LaunchDelivery::ignored;
    // One file at a time. An open file stays open. A second file delivered with
    // the first, or a file that arrives while opening, only brings the window forward.
    if(state_.value("active").toBool() || busy_ || !pendingLaunchPath_.isEmpty()) return LaunchDelivery::attention;
    if(state_.value("unlockRequired").toBool() && absoluteLaunchPath(state_.value("path").toString())==path) return LaunchDelivery::attention;
    setLaunchDocument(path);
    if(launchHeld_) releaseLaunchHold();
    else emit externalDocument();
    return LaunchDelivery::open;
}
QString ImportModel::launchFileKind(const QString& path) const {
    if(statementExtension(path)) return QStringLiteral("statement");
    const auto suffix=QFileInfo(path).suffix().toLower();
    if(suffix=="ispentit" || suffix=="spentit") return QStringLiteral("document");
    return QStringLiteral("other");
}
QString ImportModel::pendingStatementName() const { return QFileInfo(pendingStatement_).fileName(); }
void ImportModel::setStatementNotice(const QString& message) {
    statementNotice_=message;
    emit statementNoticeChanged();
}
void ImportModel::refuseStatement(const QString& reason) {
    const auto message=statementRefusalText(reason);
    if(!message.isEmpty()) setStatementNotice(message);
}
bool ImportModel::holdStatement(const QString& requested) {
    const auto path=absoluteLaunchPath(requested);
    if(path.isEmpty() || !statementExtension(path)) return false;
    if(!pendingStatement_.isEmpty() && pendingStatement_!=path) return false;
    if(pendingStatement_!=path) { pendingStatement_=path; emit pendingStatementChanged(); }
    if(!statementNotice_.isEmpty()) setStatementNotice({});
    return true;
}
void ImportModel::clearPendingStatement() {
    if(pendingStatement_.isEmpty()) return;
    pendingStatement_.clear();
    emit pendingStatementChanged();
}
ImportModel::LaunchDelivery ImportModel::deliverLaunchStatement(const QString& requested) {
    const auto path=absoluteLaunchPath(requested);
    if(path.isEmpty() || !statementExtension(path)) return LaunchDelivery::ignored;
    if(!pendingStatement_.isEmpty()) {
        if(pendingStatement_==path) { if(launchHeld_) releaseLaunchHold(); return LaunchDelivery::attention; }
        refuseStatement(QStringLiteral("several"));
        return LaunchDelivery::attention;
    }
    const auto question=state_.value("importDateQuestion").toMap();
    const bool waiting=busy_ || state_.value("importDestination").toBool() || !state_.value("importPlan").toList().isEmpty() || !question.value("example").toString().isEmpty();
    if(waiting) {
        refuseStatement(busy_ ? QStringLiteral("busy") : QStringLiteral("several"));
        return LaunchDelivery::attention;
    }
    pendingStatement_=path;
    if(!statementNotice_.isEmpty()) statementNotice_.clear();
    emit pendingStatementChanged();
    emit statementNoticeChanged();
    if(launchHeld_) releaseLaunchHold();
    emit externalStatement();
    return LaunchDelivery::open;
}
ImportModel::~ImportModel() {pool_.waitForDone();worker_->gateway->close();}
void ImportModel::setRememberWindowPosition(bool enabled) {
    if(rememberWindowPosition_==enabled)return;
    rememberWindowPosition_=enabled;
    QSettings settings;settings.setValue("Window/rememberPosition",enabled);settings.sync();
    if(settings.status()!=QSettings::NoError){error_="The window-geometry preference could not be saved.";emit changed();}
    emit windowPreferencesChanged();
}
void ImportModel::restoreWindowPosition(QObject* object) {
    auto* window=qobject_cast<QWindow*>(object);
    if(!window)return;
    // Track normal placement in memory, including while the preference is off.
    // Deferred sampling avoids recording maximized/full-screen transition geometry.
    if(!window->property("ispentitGeometryObserved").toBool()) {
        window->setProperty("ispentitGeometryObserved",true);
        const auto sample=[window]{
            if(!window->isVisible() || window->windowState()==Qt::WindowMinimized)return;
            window->setProperty("ispentitLastWindowState",int(window->windowState()));
            if(window->windowState()==Qt::WindowNoState){
                window->setProperty("ispentitNormalPosition",window->framePosition());
                window->setProperty("ispentitNormalSize",window->size());
            }
        };
        const auto schedule=[window,sample]{QTimer::singleShot(0,window,sample);};
        connect(window,&QWindow::xChanged,window,schedule);connect(window,&QWindow::yChanged,window,schedule);
        connect(window,&QWindow::widthChanged,window,schedule);connect(window,&QWindow::heightChanged,window,schedule);
        connect(window,&QWindow::windowStateChanged,window,schedule);
        connect(window,&QWindow::visibleChanged,window,schedule);
    }
    QSettings settings;const auto saved=settings.value("Window/position");
    int state=int(Qt::WindowNoState);
    if(rememberWindowPosition_ && saved.canConvert<QPoint>()) {
        const QPoint position=saved.toPoint();
        QSize size=settings.value("Window/size",window->size()).toSize();if(!size.isValid() || size.isEmpty())size=window->size();
        QScreen* target=QGuiApplication::primaryScreen();qreal largest=0;
        const QRectF bounds{QPointF(position),QSizeF(size)};
        for(auto* screen:QGuiApplication::screens()){
            const auto overlap=bounds.intersected(QRectF(screen->availableGeometry()));
            const qreal area=overlap.width()*overlap.height();
            if(area>largest){largest=area;target=screen;}
        }
        if(target){
            window->setScreen(target);window->create();
            const auto available=target->availableGeometry();const auto margins=window->frameMargins();
            size.setWidth(std::clamp(size.width(),std::max(1,window->minimumWidth()),std::max(window->minimumWidth(),available.width()-margins.left()-margins.right())));
            size.setHeight(std::clamp(size.height(),std::max(1,window->minimumHeight()),std::max(window->minimumHeight(),available.height()-margins.top()-margins.bottom())));
            window->resize(size);
            window->setFramePosition({std::clamp(position.x(),available.left(),available.left()+std::max(0,available.width()-size.width()-margins.left()-margins.right())),
                                      std::clamp(position.y(),available.top(),available.top()+std::max(0,available.height()-size.height()-margins.top()-margins.bottom()))});
        }
        state=settings.value("Window/state",int(Qt::WindowNoState)).toInt();
    }
    window->setProperty("ispentitNormalPosition",window->framePosition());window->setProperty("ispentitNormalSize",window->size());
    if(state==int(Qt::WindowMaximized))window->showMaximized();
    else if(state==int(Qt::WindowFullScreen))window->showFullScreen();
    else window->showNormal(); // A minimized application must reopen visibly.
}
bool ImportModel::saveWindowPosition(QObject* object) {
    auto* window=qobject_cast<QWindow*>(object);
    if(!rememberWindowPosition_ || !window)return true;
    const bool normal=window->windowState()==Qt::WindowNoState;
    const auto position=normal?QVariant(window->framePosition()):window->property("ispentitNormalPosition");
    const auto size=normal?QVariant(window->size()):window->property("ispentitNormalSize");
    const int state=window->windowState()==Qt::WindowMinimized?window->property("ispentitLastWindowState").toInt():int(window->windowState());
    QSettings settings;bool preferencesChanged=false;
    const auto store=[&](const char* key,const QVariant& value){if(value.isValid() && settings.value(key)!=value){settings.setValue(key,value);preferencesChanged=true;}};
    store("Window/position",position);store("Window/size",size);store("Window/state",state);
    if(!preferencesChanged)return true;
    settings.sync();if(settings.status()==QSettings::NoError)return true;
    error_="The window geometry could not be saved. Disable Remember window geometry to quit without saving it.";emit changed();return false;
}
namespace {
constexpr int ledgerColumnMinimumPx=24;
constexpr int ledgerColumnMaximumPx=4000;
QString ledgerColumnKey(bool report) {return report?QStringLiteral("Ledger/reportColumns"):QStringLiteral("Ledger/accountColumns");}
int ledgerColumnCount(bool report) {return report?7:6;}
QStringList readLedgerColumnWidths(bool report) {
    const auto stored=QSettings().value(ledgerColumnKey(report)).toStringList();
    if(stored.size()!=ledgerColumnCount(report)) return {};
    QStringList widths;
    for(const auto& value:stored) {
        bool ok=false;const int width=value.toInt(&ok);
        if(!ok || width<ledgerColumnMinimumPx || width>ledgerColumnMaximumPx) return {};
        widths.push_back(QString::number(width));
    }
    return widths;
}
}
QVariantList ImportModel::ledgerColumnWidths(bool report) const {
    QVariantList widths;for(const auto& value:readLedgerColumnWidths(report)) widths.push_back(value.toInt());return widths;
}
bool ImportModel::saveLedgerColumnWidths(bool report,const QVariantList& widths) {
    const auto fail=[&]{error_="The column widths could not be saved. Check that Settings is writable and try again.";emit changed();return false;};
    if(widths.size()!=ledgerColumnCount(report)) return fail();
    QStringList clean;clean.reserve(widths.size());
    for(const auto& value:widths) {
        bool ok=false;const int width=qRound(value.toDouble(&ok));
        if(!ok || width<ledgerColumnMinimumPx || width>ledgerColumnMaximumPx) return fail();
        clean.push_back(QString::number(width));
    }
    QSettings settings;const auto key=ledgerColumnKey(report);const auto prior=settings.value(key);
    settings.setValue(key,clean);settings.sync();
    if(settings.status()!=QSettings::NoError) {
        if(prior.isValid()) settings.setValue(key,prior); else settings.remove(key);
        return fail();
    }
    if(error_.startsWith(QStringLiteral("The column widths"))) {error_.clear();emit changed();}
    return true;
}
QStringList ImportModel::currencies() const {QStringList out;for(const auto& c:supported_currencies())out<<text(c.code);return out;}
QString ImportModel::suggestedPath() const {return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)+"/iSpentIt.ispentit";}
QUrl ImportModel::documentsFolder() const {return QUrl::fromLocalFile(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation));}
QUrl ImportModel::suggestedFile() const {return QUrl::fromLocalFile(suggestedPath());}
QString ImportModel::datasetFilename(const QString& path) const {return path.endsWith(".ispentit",Qt::CaseInsensitive) || path.endsWith(".spentit",Qt::CaseInsensitive)?path:path+".ispentit";}
QString ImportModel::localPath(const QUrl& url) const {return url.toLocalFile();}
QString ImportModel::newIdentity() const {return QUuid::createUuid().toString(QUuid::WithoutBraces);}
int ImportModel::selectedRowIndex() const {return state_.value("selectedIndex",-1).toInt();}
QVariantMap ImportModel::rowIdentity(int row) const {
    if(row<0 || row>=rowCount()) return {};
    const auto& id=rows_->rows[rows_->order[static_cast<std::size_t>(row)]].identity;
    return {{"batch",text(id.batch)},{"ordinal",static_cast<int>(id.ordinal)}};
}
QVariantMap ImportModel::rowRecord(int row) const {return data(index(row),Qt::UserRole).toMap();}
int ImportModel::occurrenceIndex(const QString& batch,int ordinal) const {
    if(!rows_ || ordinal<0) return -1;
    const auto id=batch.toStdString();
    for(std::size_t i=0;i<rows_->order.size();++i) {
        const auto& occurrence=rows_->rows[rows_->order[i]].identity;
        if(occurrence.batch==id && occurrence.ordinal==static_cast<std::size_t>(ordinal)) return static_cast<int>(i);
    }
    return -1;
}
int ImportModel::rowCount(const QModelIndex& p) const {return p.isValid() || !rows_?0:static_cast<int>(rows_->order.size());}
QVariant ImportModel::data(const QModelIndex& index,int role) const {
    const AmountFormat amountFormat{state_.value("amountFormatting",true).toBool(),str(state_.value("amountStyle","comma-dot"))};
    if(!index.isValid() || index.row()<0 || index.row()>=rowCount() || role!=Qt::UserRole) return {};
    const auto i=rows_->order[static_cast<std::size_t>(index.row())];
    const auto& r=rows_->rows[i];const auto& t=r.draft.transaction;const auto amount=t.effective_total();
    // QML requests only visible delegates: no per-account QVariant tree.
    const auto labels=state_.value("categoryById").toMap();
    auto row=draft(r.draft,labels,state_.value("dateFormat","YYYY-MM-DD").toString().toStdString(),amountFormat);
    if(state_.value("categoriesSupported").toBool()) {
        auto splits=row.value("splits").toList();
        for(qsizetype n=0;n<splits.size();++n) {auto a=splits[n].toMap();a["categoryDisplay"]=text(t.allocations()[static_cast<std::size_t>(n)].category);splits[n]=a;}
        row["splits"]=splits;
    }
    row["batch"]=text(r.identity.batch);row["ordinal"]=static_cast<int>(r.identity.ordinal);
    row["manual"]=state_.value("manualBatches").toMap().contains(text(r.identity.batch));
    row["status"]=r.sequence==INT64_MAX?"New transaction":r.committed?"Committed":"Draft";
    if(r.repeated_payee)row["importWarning"]=text(qif::repeated_payee_warning);
    row["category"]=t.allocations().size()==1?text(t.allocations()[0].category):"Split";
    row["withdrawal"]=amount.units()<0?money(amount,amountFormat).mid(1):"";
    row["deposit"]=amount.units()>=0?money(amount,amountFormat):"";
    row["balance"]=money(rows_->balances[i],amountFormat);
    if(state_.value("reportLedgerActive").toBool()){
        const auto info=state_.value("reportRowInfo").toMap().value(text(r.identity.batch)+":"+QString::number(r.identity.ordinal)).toMap();
        row["reportAccount"]=info.value("account");row["reportIncluded"]=info.value("included");row["reportMatches"]=info.value("matches");row["reportAllocations"]=info.value("allocations");row["balance"]="";
    }
    return row;
}
QHash<int,QByteArray> ImportModel::roleNames() const {return {{Qt::UserRole,"record"}};}
bool ImportModel::reorderAccounts(const QStringList& ids) {
    if(busy_ || !state_.value("active").toBool())return false;
    const auto accounts=state_.value("accounts").toList();
    QSet<QString> expected;for(const auto& value:accounts)expected.insert(value.toMap().value("id").toString());
    const QSet<QString> requested(ids.begin(),ids.end());
    if(ids.size()!=accounts.size() || requested!=expected){error_="The account list changed. Try dragging the account again.";emit changed();return false;}
    QSettings settings;const auto key=worker_->sortDocument+"/SidebarOrder";
    const auto prior=settings.value(key);
    settings.setValue(key,ids);settings.sync();
    if(settings.status()!=QSettings::NoError){
        if(prior.isValid())settings.setValue(key,prior);else settings.remove(key);
        error_="The account order could not be saved. Check that Settings is writable and try again.";emit changed();return false;
    }
    state_["sidebarAccounts"]=sidebarAccounts(accounts,key);error_.clear();emit changed();return true;
}

void ImportModel::requestCancel() {
    if(busy_ && operation_ && operation_->request()) {diag::Collector::instance().cancel(diagnosticOperation_,diag::Code::requested);phase_="Cancellation requested";emit changed();}
}
void ImportModel::command(const QString& action,const QVariantMap& args) {
    const AmountFormat amountFormat{state_.value("amountFormatting",true).toBool(),str(state_.value("amountStyle","comma-dot"))};
    auto& observer=diag::Collector::instance();
    auto safeAction=diag::Action::unclassified;
    for(unsigned i=1;i<static_cast<unsigned>(diag::Action::count);++i){
        const auto candidate=static_cast<diag::Action>(i);const auto name=diag::name(candidate);
        if(action==QLatin1StringView(name.data(),static_cast<qsizetype>(name.size()))){safeAction=candidate;break;}
    }

    if(busy_) {
        if(action=="inspect" && activeAction_=="select") {
            if(deferredDiagnostic_)observer.admit(safeAction,diag::EventKind::superseded,deferredDiagnostic_);
            deferredDiagnostic_=observer.admit(safeAction,diag::EventKind::deferred);observer.deferred(deferredDiagnostic_);pendingInspection_=args;
        } else observer.admit(safeAction,diag::EventKind::rejected_busy);
        return;
    }
    if(safeAction==diag::Action::unclassified){observer.admit(safeAction,diag::EventKind::rejected_invalid);diagnosticOperation_=0;}
    else diagnosticOperation_=observer.admit(safeAction,diag::EventKind::admitted,resumedDiagnostic_);
    resumedDiagnostic_=0;
    const auto diagnosticId=diagnosticOperation_;
    // A plain selection uses only the published immutable ledger and cached
    // relationship flags. With no command in flight, the worker's selection
    // identities can be updated here without SQL, a model reset, or global busy
    // presentation. Range/toggle selection retains the bounded worker path.
    if(action=="select" && !args.contains("mode") && !args.value("range").toBool() && !args.value("toggle").toBool()) {
        diag::Scope scope(diagnosticId);observer.start(diagnosticId);
        try {
            const int row=args.value("row",-1).toInt();
            if(!rows_ || rows_!=worker_->cachedView || row<0 || static_cast<std::size_t>(row)>=rows_->order.size())throw std::invalid_argument("Selection row is unavailable");
            const auto& record=rows_->rows[rows_->order[static_cast<std::size_t>(row)]];const auto& id=record.identity;
            if(worker_->selection.size()==1 && worker_->selection.contains(id) && worker_->selectionFocus==id && worker_->selectionAnchor==id && !args.value("firstSearchSelection").toBool()) {
                observer.finish(diagnosticId,diag::Result::succeeded,diag::Persistence::not_applicable,diag::Presentation::model_applied);observer.applied(diagnosticId);return;
            }
            auto value=draft(record.draft,worker_->categoryById,worker_->dateFormat,amountFormat);
            value["batch"]=text(id.batch);value["ordinal"]=static_cast<int>(id.ordinal);value["committed"]=record.committed;value["transferLinked"]=worker_->cachedLinkedRows.contains(id);
            auto next=state_;next["selection"]=QVariantList{value};next["selectionKeys"]=QVariantMap{{text(id.batch)+":"+QString::number(id.ordinal),true}};next["selectionCount"]=1;next["selectionIndex"]=row;next["selectionFocusKey"]=text(id.batch)+":"+QString::number(id.ordinal);
            worker_->selection={id};worker_->selectionFocus=id;worker_->selectionAnchor=id;state_=std::move(next);error_.clear();
            observer.finish(diagnosticId,diag::Result::succeeded,diag::Persistence::not_applicable,diag::Presentation::model_applied);observer.applied(diagnosticId);
            emit changed();emit completed(action,true);
        } catch(const std::exception& error) {
            error_=QString::fromUtf8(error.what());observer.finish(diagnosticId,diag::Result::failed,diag::Persistence::not_applicable,diag::Presentation::failed);emit changed();emit completed(action,false);
        }
        return;
    }
    activeAction_=action;
    operation_=std::make_shared<app::OperationContext>();
    const auto operation=operation_;
    if(observer.enabled())try{operation->observeCancellation=[diagnosticId](app::OperationContext::State state){diag::Collector::instance().cancel(diagnosticId,state==app::OperationContext::available?diag::Code::available:state==app::OperationContext::requested?diag::Code::requested:diag::Code::sealed);};}catch(...){observer.healthFailure();}
    if(!action.startsWith("exchange_") && !action.startsWith("report_pdf_") && action!="report_show" && action!="probe" && action!="open" && action!="unlock" && action!="import" && action!="confirm_import_date" && action!="confirm_import_destination" && action!="map_import" && action!="resolve_import_categories" && action!="resume" && action!="query" && action!="rules_preview" && action!="rules_apply" && action!="rules_account_apply" && action!="rules_save" && action!="rules_reapply_preview" && action!="rules_reapply_apply" && action!="transfer_candidates" && action!="review_batch" && action!="assign_transfer_batch" && action!="release_transfer_batch" && action!="rename_payee_selection" && action!="set_memo_selection" && action!="restore_imported_selection" && action!="delete_selection" && action!="preview_deletion") operation->seal();
    observer.cancel(diagnosticId,operation->state.load()==app::OperationContext::sealed?diag::Code::sealed:diag::Code::available);
    operation->progress=[this,weak=std::weak_ptr(operation)](std::string_view value) {
        const auto operation=weak.lock();
        if(!operation) return;
        const auto label=text(value);
        // Automatic matching reports one pair at a time. Wait until the window
        // has shown that line so Cancel is seen before the next pair starts.
        const bool wait=label.startsWith(QStringLiteral("Merging duplicate suggestions")) || label.startsWith(QStringLiteral("Linking transfer suggestions")) || label==QStringLiteral("Checking duplicate and transfer suggestions") || label.startsWith(QStringLiteral("Linking transfers, "));
        QMetaObject::invokeMethod(this,[this,operation,label]{
            if(busy_ && operation_==operation && !cancellationRequested() && phase_!=label) {phase_=label;emit changed();}
        },wait && QThread::currentThread()!=thread()?Qt::BlockingQueuedConnection:Qt::QueuedConnection);
    };
    phase_=phaseFor(action);
    busy_=true;error_.clear();emit changed();
    struct Result {QVariantMap state;std::shared_ptr<const app::LedgerView> rows;QString error;bool success=false;int changedRow=-1;};
    auto* watcher=new QFutureWatcher<Result>(this);
    connect(watcher,&QFutureWatcher<Result>::finished,this,[this,watcher,action,diagnosticId]{
        diag::Scope scope(diagnosticId);diag::Span applySpan(diag::Code::model_apply);
        auto result=watcher->result();watcher->deleteLater();
        if(rows_!=result.rows) {
            const bool oneRow=result.changedRow>=0 && result.rows && rows_ && result.rows->order.size()==rows_->order.size();
            if(!oneRow)beginResetModel();
            state_=std::move(result.state);auto retired=std::move(rows_);rows_=std::move(result.rows);
            if(oneRow){
                const auto changedIndex=index(result.changedRow,0);
                emit dataChanged(changedIndex,changedIndex,{Qt::UserRole});
            }else endResetModel();
            // Destruction of large retired snapshots must not stall the UI thread.
            diag::Collector::instance().job(true);
            pool_.start([retired=std::move(retired),diagnosticId]() mutable {diag::Scope scope(diagnosticId);diag::Span span(diag::Code::cleanup);retired.reset();diag::Collector::instance().job(false);});
        } else state_=std::move(result.state);
        diag::Collector::instance().applied(diagnosticId,action=="close" || action=="open" || action=="unlock" || action=="create");
        auto finish=[this,action,error=std::move(result.error),success=result.success]() mutable {
            error_=std::move(error);busy_=false;phase_.clear();operation_->progress={};operation_.reset();
            if(action=="open" || action=="unlock" || action=="probe" || action=="create" || action=="close") pendingLaunchPath_.clear();
            emit changed();emit completed(action,success);
            if(pendingInspection_ && !busy_){auto args=std::move(*pendingInspection_);pendingInspection_.reset();resumedDiagnostic_=deferredDiagnostic_;deferredDiagnostic_=0;diag::Collector::instance().deferred(0);if(state_.value("active").toBool())command("inspect",args);else{diag::Collector::instance().admit(diag::Action::inspect,diag::EventKind::superseded,resumedDiagnostic_);resumedDiagnostic_=0;}}
        };
        if(action=="close" && result.success) {
            // The serial pool may still own the retired ledger snapshot above.
            // Keep shutdown busy and the window visible until that cleanup ends.
            auto* drained=new QFutureWatcher<void>(this);
            connect(drained,&QFutureWatcher<void>::finished,this,[drained,finish=std::move(finish)]() mutable {
                drained->deleteLater();finish();
            });
            drained->setFuture(QtConcurrent::run(&pool_,[]{}));
        } else finish();
    });
    watcher->setFuture(QtConcurrent::run(&pool_,[worker=worker_,action,args,operation,diagnosticId,safeAction]{
        diag::Scope scope(diagnosticId);diag::Span workerSpan(diag::Code::worker);auto& observer=diag::Collector::instance();observer.start(diagnosticId);
        auto outcome=diag::Result::failed;auto persistence=diag::Persistence::unknown;auto presentation=diag::Presentation::awaiting_refresh;
        Result result; bool unlock=false,uncertain=false;
        const auto base=worker->editBase(action);
        try {worker->execute(action,args,*operation);result.success=true;outcome=diag::Result::succeeded;
            // Successful return from these existing complete commands confirms persistence.
            switch(safeAction) {
            case diag::Action::create_account:
            case diag::Action::rename_account:
            case diag::Action::archive_account:
            case diag::Action::reactivate_account:
            case diag::Action::delete_account:
            case diag::Action::correct_opening:
            case diag::Action::reassign_currency:
            case diag::Action::undo_account:
            case diag::Action::map_import:
            case diag::Action::group_balance:
            case diag::Action::group_abort:
            case diag::Action::group_resolve_transfers:
            case diag::Action::resume:
            case diag::Action::save:
            case diag::Action::commit:
            case diag::Action::discard:
            case diag::Action::opening:
            case diag::Action::apply_change:
            case diag::Action::apply_bulk:
            case diag::Action::apply_category:
            case diag::Action::backup:
            case diag::Action::change_password:
                persistence=diag::Persistence::confirmed_saved;break;
            case diag::Action::probe:
            case diag::Action::open:
            case diag::Action::unlock:
            case diag::Action::close:
            case diag::Action::select:
            case diag::Action::select_account:
            case diag::Action::inspect:
            case diag::Action::query:
            case diag::Action::evidence:
            case diag::Action::history:
            case diag::Action::entry_history:
            case diag::Action::rules_load:
            case diag::Action::rules_preview:
            case diag::Action::rules_reapply_preview:
            case diag::Action::preview_change:
            case diag::Action::preview_category:
            case diag::Action::transfer_candidates:
            case diag::Action::prepare_create:
            case diag::Action::cancel_change:
            case diag::Action::cancel_bulk:
            case diag::Action::cancel_merge:
            case diag::Action::cancel_reapply:
            case diag::Action::category_select:
            case diag::Action::rules_discard:
            case diag::Action::rules_prefill:
            case diag::Action::cancel_category_preview:
            case diag::Action::category_list:
            case diag::Action::preview_bulk:
            case diag::Action::cancel_import_mapping:
                persistence=diag::Persistence::not_applicable;break;
            default:break;
            }
        }
        catch(const app::OperationOutcomeUnknown& e){uncertain=true;worker->gateway->close();worker->active=false;worker->selected.clear();worker->receipt.clear();worker->selectedBatch.clear();worker->invalidate();result.error=QString::fromUtf8(e.what());}
        catch(const app::OperationCancelled& e){outcome=diag::Result::cancelled;if(action!="query" && !action.startsWith("report_pdf_"))worker->invalidate();result.error=QString::fromUtf8(e.what());}
        catch(const app::UnlockRequired& e){worker->invalidate();result.error=QString::fromUtf8(e.what());unlock=true;}
        catch(const std::exception& e){if(action!="query" && action!="date_format" && !action.startsWith("report_pdf_"))worker->invalidate();result.error=QString::fromUtf8(e.what());}
        if(!result.success && worker->active && (action=="import" || action=="confirm_import_date" || action=="confirm_import_destination" || action=="map_import")) {
            try {if(worker->gateway->repository().cleanup_incomplete_imports())result.error+=" Incomplete import preparation was removed; you can import the file again.";}
            catch(...) {worker->gateway->close();worker->active=false;worker->selected.clear();worker->selectedBatch.clear();result.error="Interrupted import cleanup failed. Reopen to retry cleanup before making further changes.";}
            worker->invalidate();
        }
        if(safeAction==diag::Action::preview_import_undo)persistence=diag::Persistence::not_applicable;
        if(worker->diagnosticUnchanged)persistence=diag::Persistence::confirmed_unchanged;
        if(worker->diagnosticSaved || diag::context().saved)persistence=diag::Persistence::confirmed_saved;
        if(worker->diagnosticPresentationFailed && outcome!=diag::Result::cancelled)presentation=diag::Presentation::failed;
        if(uncertain)persistence=diag::Persistence::unknown;
        operation->state.store(app::OperationContext::sealed);observer.cancel(diagnosticId,diag::Code::sealed);
        operation->checkpoint((action=="open" || action=="unlock" || action=="import" || action=="map_import" || action=="resolve_import_categories")?"Checking for possible duplicates…":"Refreshing ledger");
        try {
            if(result.success && base)result.changedRow=worker->refreshLedger(*base);
            auto snapshot=worker->snapshot();result.state=std::move(snapshot.first);result.rows=std::move(snapshot.second);
        }
        catch(const std::exception&){
            presentation=diag::Presentation::failed;
            worker->invalidate();
            const auto ruleOperation=worker->ruleReceipt.value("operation").toString();
            const auto reapplyOperationText=worker->reapplyReceipt.value("operation").toString();
            result.error=(action=="report_pdf_save" && result.success)?"The PDF was saved, but the screen could not update. Reopen the iSpentIt file before continuing."
                :((action=="save_manual" || action=="save" || action=="accept_edit" || action=="undo_edit" || action=="rename_payee_selection" || action=="set_memo_selection" || action=="restore_imported_selection") && worker->diagnosticSaved)?"Edit was saved, but its view could not be refreshed. Reopen and inspect the transaction before retrying."
                :((action=="undo_action" || action=="redo_action") && worker->diagnosticSaved)?"The change was saved, but the screen could not update. Reopen the file before continuing."
                :(action=="delete_selection" && worker->diagnosticSaved)?"The transactions were deleted, but the screen could not update. Reopen the file before continuing."
                 :(action=="undo_import" && worker->diagnosticSaved)?"The import was undone, but the screen could not update. Reopen the file and check the transactions before continuing."
                :(action=="create_account" && result.success)?"Account was created, but its view could not be refreshed. Reopen and inspect the account list before retrying."
                :(action=="bank_match_account_settings" && worker->diagnosticSaved)?"The bank match setting was saved, but the screen could not update. Reopen the file and check Settings."
                :(action=="date_format" && worker->diagnosticSaved)?"The date format was saved, but the screen could not update. Reopen the file and check Settings."
                :((action=="map_import" || action=="resolve_import_categories" || action=="group_abort" || action=="resume") && result.success)?"Import operation was saved, but its view could not be refreshed. Reopen and inspect the retained import before retrying."
                :((action=="review_answer" || action=="review_batch" || action=="review_undo") && result.success)?"Review decision was saved, but its view could not be refreshed. Reopen and inspect Review before retrying."
                :(action=="unmerge" && result.success)?"Unmerge was saved, but the screen could not update. Reopen the file and check the ledger before making more changes."
                :((action.startsWith("transfer_") || action=="assign_transfer_batch" || action=="release_transfer_batch" || action=="undo_transfer_assignment") && result.success)?"Transfer operation was saved, but its view could not be refreshed. Reopen and inspect transfers before retrying."
                :(action=="apply_category" && !worker->categoryReceipt.isEmpty())?"Category change was saved, but the refreshed view could not be loaded. Reopen and inspect category history; do not apply it again."
                :(action=="apply_change" && !worker->changeReceipt.isEmpty())?"Your change was saved, but the screen could not update. Reopen the file and check the transaction before making more changes."
                :((action=="rules_apply" || action=="rules_account_apply" || action=="rules_account_undo") && !ruleOperation.isEmpty())?ruleApplyRefreshFailure(ruleOperation)
                :(action=="rules_save" && !ruleOperation.isEmpty())?ruleSaveRefreshFailure(ruleOperation)
                :(action=="rules_reapply_apply" && !reapplyOperationText.isEmpty())?ruleReapplyRefreshFailure(reapplyOperationText)
                :(action=="apply_bulk" && !worker->bulkReceipt.isEmpty())?"Your changes were saved, but the screen could not update. Reopen the file and check the transactions before making more changes."
                :((action=="rename_account" || action=="archive_account" || action=="reactivate_account" || action=="delete_account" || action=="correct_opening" || action=="reassign_currency" || action=="undo_account") && result.success)?"Account command was saved, but its view could not be refreshed. Reopen and inspect the account before retrying."
                :"The screen could not update. Close and reopen the file before continuing.";
            worker->gateway->close();worker->active=false;worker->selected.clear();worker->receipt.clear();
            result.state={{"active",false},{"path",worker->path},{"bulkReceipt",worker->bulkReceipt},{"changeReceipt",worker->changeReceipt},{"categoryReceipt",worker->categoryReceipt},{"ruleReceipt",worker->ruleReceipt},{"reapplyReceipt",worker->reapplyReceipt}};
            result.success=false;
        }
        observer.finish(diagnosticId,outcome,persistence,presentation);
        result.state["unlockRequired"]=unlock || worker->welcomePassword;return result;
    }));
}

bool ImportModel::passwordMatches(const QString& password) const {
    if(!worker_ || !worker_->gateway) return false;
    try {return worker_->gateway->password_matches(password.toUtf8().toStdString());}
    catch(const std::exception&) {return false;}
}
bool ImportModel::accountNameMatches(const QString& name,const QString& selected) { return app::account_name_matches(str(name),str(selected)); }
bool ImportModel::categoryNameMatches(const QString& name,const QString& selected,bool includeChildren) {
    try {return ispentit::app::category_name_matches(name.toStdString(),selected.toStdString(),includeChildren);}
    catch(const std::invalid_argument&) {return false;} // Incomplete text is not yet a selectable category name.
    catch(const std::exception& error) {error_=QString::fromUtf8(error.what());emit changed();return false;}
}

QString ImportModel::suggestedDateFormat(const QString& currency) const {return text(suggested_date_format(currency.toStdString()));}
QString ImportModel::todayDisplay() const {return text(display_date(QDate::currentDate().toString(Qt::ISODate).toStdString(),state_.value("dateFormat","YYYY-MM-DD").toString().toStdString()));}
QString ImportModel::dateFormatExample(const QString& format) const {try{return text(display_date("2026-10-28",format.toStdString()));}catch(const std::invalid_argument&){return {};}}

void ImportModel::observeUi(const QVariantMap& values) {
    auto& observer=diag::Collector::instance();if(!observer.enabled())return;
    try {
    diag::Ui ui;ui.generation=values.value("generation").toULongLong();
    ui.surface=diag::surface(values.value("surface").toString().toStdString());
    ui.modal_mask=values.value("modals").toULongLong() & ((1ULL<<40)-1);
    ui.pending_mask=values.value("pending").toULongLong() & 4095;
    ui.control_visible=values.value("visibleControls").toULongLong() & 65535;
    ui.control_enabled=values.value("enabledControls").toULongLong() & 65535;
    ui.selection=state_.value("selectionCount").toUInt();ui.filtered=static_cast<std::uint32_t>(rowCount());
    ui.loaded=rows_?static_cast<std::uint32_t>(rows_->rows.size()):0;
    ui.delegates=values.value("delegates").toUInt();ui.first=values.value("first",-1).toInt();ui.last=values.value("last",-1).toInt();
    ui.editor_kind=std::clamp(values.value("editorKind").toInt(),0,3);
    for(const auto& value:values.value("modalStack").toList()){
        const int code=value.toInt();if(code<0 || code>30 || ui.modal_count==ui.modal_stack.size())continue;
        ui.modal_stack[ui.modal_count++]=static_cast<unsigned>(code);
        ui.modal_mask|=1ULL<<static_cast<unsigned>(code);
    }
    ui.focus_role=std::clamp(values.value("focusRole").toInt(),0,11);
    ui.sort=state_.value("sort").toInt();ui.descending=state_.value("descending").toBool();
    ui.projected=state_.value("mode")=="Projected";ui.search=values.value("search").toBool();ui.search_valid=values.value("searchValid").toBool();
    ui.sidebar=values.value("sidebar").toBool();ui.dirty=values.value("dirty").toBool();ui.selected_visible=values.value("selectedVisible").toBool();
    const auto group=state_.value("importGroup").toMap();ui.blockers=static_cast<std::uint32_t>(group.value("blockers").toList().size());ui.blockers_total=group.value("unresolved").toUInt();
    ui.native_exposed=false;
    if(QGuiApplication::platformName()!="offscreen" && QGuiApplication::platformName()!="minimal")for(auto* window:QGuiApplication::topLevelWindows())if(window->isExposed() && window->visibility()!=QWindow::Minimized)ui.native_exposed=true;
    ui.interaction_ready=values.value("ready").toBool() && !busy_;
    // Native chooser pixels are outside this QQuickWindow frame proxy.
    if(ui.modal_mask & ((1ULL<<8)|(1ULL<<9)|(1ULL<<11)|(1ULL<<12)))ui.native_exposed=false;
    observer.publish(ui);
    const auto uiRevision=observer.snapshot(UINT64_MAX).ui.revision;
    if(!ui.native_exposed)diagnosticFrameRequested_=UINT64_MAX;
    if(ui.interaction_ready && ui.native_exposed && diagnosticFrameRequested_!=uiRevision){
        diagnosticFrameRequested_=uiRevision;
        for(auto* window:QGuiApplication::topLevelWindows())if(window->isExposed())window->requestUpdate();
    }
    }catch(...){observer.healthFailure();}
}

QVariantMap ImportModel::amountValue(const QString& expression,const QString& definition) const {
    const AmountFormat amountFormat{state_.value("amountFormatting",true).toBool(),str(state_.value("amountStyle","comma-dot"))};
    try {
        return {{"valid",true},{"amount",money(evaluate_amount(str(expression),Currency::from_definition(str(definition)),amountFormat),amountFormat)}};
    } catch(const std::exception& e) { return {{"valid",false},{"error",QString::fromUtf8(e.what())}}; }
}

QVariantMap ImportModel::splitAmounts(const QString& totalText,const QVariantList& amounts,bool automatic,const QString& definition,int remainderIndex) const {
    const AmountFormat amountFormat{state_.value("amountFormatting",true).toBool(),str(state_.value("amountStyle","comma-dot"))};
    try {
        if(amounts.empty() || amounts.size()>static_cast<qsizetype>(qif::max_allocations))throw std::invalid_argument("Enter between 1 and 1000 splits.");
        const auto currency=Currency::from_definition(str(definition));
        const auto total=evaluate_amount(str(totalText),currency,amountFormat);
        std::vector<Money> values;
        if(automatic && (remainderIndex<0 || remainderIndex>=amounts.size()))throw std::invalid_argument("Choose a valid balancing split.");
        for(qsizetype i=0;i<amounts.size();++i)if(!automatic || i!=remainderIndex)values.push_back(evaluate_amount(str(amounts[i]),currency,amountFormat));
        if(automatic)values.insert(values.begin()+remainderIndex,split_remainder(total,values));
        const auto sum=imports::sum(currency,values);
        QVariantList formatted;for(const auto& value:values)formatted.push_back(money(value,amountFormat));
        return {{"valid",true},{"balanced",sum==total},{"sum",money(sum,amountFormat)},{"total",money(total,amountFormat)},{"amounts",formatted}};
    }catch(const std::exception& e){return {{"valid",false},{"error",QString::fromUtf8(e.what())}};}
}

int ImportModel::chooseSplitRemainder(const QString& totalText,const QVariantList& splits,const QString& definition) const {
    const AmountFormat amountFormat{state_.value("amountFormatting",true).toBool(),str(state_.value("amountStyle","comma-dot"))};
    try {
        const auto currency=Currency::from_definition(str(definition));
        const auto total=evaluate_amount(str(totalText),currency,amountFormat).units();
        int best=-1;bool bestSame=false;std::uint64_t largest=0;
        for(qsizetype i=0;i<splits.size();++i){
            const auto part=splits[i].toMap();if(part.value("transferAmount").toBool())continue;
            const auto units=evaluate_amount(str(part.value("amount")),currency,amountFormat).units();
            const bool same=(total>0 && units>0) || (total<0 && units<0);
            const auto magnitude=units<0?std::uint64_t(-(units+1))+1:std::uint64_t(units);
            if(best<0 || (same && !bestSame) || (same==bestSame && magnitude>largest)){
                best=static_cast<int>(i);bestSame=same;largest=magnitude;
            }
        }
        return best;
    }catch(const std::exception&){return -1;}
}

QString ImportModel::dateDisplay(const QString& iso) const {
    try{return text(display_date(str(iso),str(state_.value("dateFormat","YYYY-MM-DD"))));}catch(const std::exception&){return {};}
}
QVariantMap ImportModel::calendarPage(const QString& display) const {
    try{
        const auto iso=display.isEmpty()?QDate::currentDate().toString(Qt::ISODate):text(parse_display_date(str(display),str(state_.value("dateFormat","YYYY-MM-DD"))));
        const auto date=QDate::fromString(iso,Qt::ISODate);const QDate first(date.year(),date.month(),1);QVariantList days;
        for(int i=0;i<42;++i){const auto d=first.addDays(i-first.dayOfWeek()%7);const bool valid=d.year()>=1 && d.year()<=9999;
            days.push_back(QVariantMap{{"iso",valid?d.toString(Qt::ISODate):QString{}},{"day",d.day()},{"month",d.month()},{"today",d==QDate::currentDate()},{"display",valid?dateDisplay(d.toString(Qt::ISODate)):QString{}}});}
        return {{"iso",iso},{"year",date.year()},{"month",date.month()},{"day",date.day()},{"days",days},{"today",QDate::currentDate().toString(Qt::ISODate)}};
    }catch(const std::exception& e){return {{"error",text(e.what())}};}
}
QString ImportModel::calendarMove(const QString& iso,int days,int months,int years) const {
    auto d=QDate::fromString(iso,Qt::ISODate);if(!d.isValid())return {};
    d=d.addYears(years).addMonths(months).addDays(days);
    return d.isValid() && d.year()>=1 && d.year()<=9999?d.toString(Qt::ISODate):iso;
}
QVariantMap ImportModel::reportPeriod(const QVariantList& values,int index) const {
    try{
        std::vector<reports::Period> periods;
        for(const auto& value:values){
            const auto p=value.toMap();
            periods.push_back({str(p.value("preset")),str(p.value("start")),str(p.value("end"))});
        }
        const auto today=QDate::currentDate().toString(Qt::ISODate).toStdString();
        const auto r=reports::resolve_period(periods,today,static_cast<std::size_t>(index));
        return {{"start",text(r.start)},{"end",text(r.end)},{"startDisplay",dateDisplay(text(r.start))},{"endDisplay",dateDisplay(text(r.end))},{"label",text(r.label)}};
    }catch(const std::exception& e){return {{"error",text(e.what())}};}
}

bool ImportModel::pdfFileExists(const QString& path) const {return QFileInfo::exists(path);}
QUrl ImportModel::fileUrl(const QString& path) const {return QUrl::fromLocalFile(path);}
