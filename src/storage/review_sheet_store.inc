namespace {
template<class State> void retain_review_ledger_entries(State& state,sqlite3_int64 before,const std::set<imports::Occurrence>& changed){
    if(state.ledger_entry_changes!=before)return;
    for(const auto& id:changed)state.ledger_entries.erase(id);
    // Bytes remain a conservative upper bound until the next full invalidation.
    state.ledger_entry_changes=sqlite3_total_changes64(state.db);
}
std::string review_key(const imports::Occurrence& id) {return std::to_string(id.batch.size())+":"+id.batch+":"+std::to_string(id.ordinal);}
std::int64_t review_generation(sqlite3* db) {Statement s(db,"SELECT revision FROM mutation_generation WHERE singleton=1");if(!s.row())fail(SQLITE_CORRUPT);return s.integer(0);}
bool review_pair(sqlite3* db,int kind,const imports::Occurrence& a,const imports::Occurrence& b) {
    Statement s(db,R"SQL(SELECT 1 FROM review_choices p JOIN review_choices q ON q.answer=p.answer AND q.kind=p.kind
      WHERE p.kind=?1 AND p.batch=?2 AND p.ordinal=?3 AND q.batch=?4 AND q.ordinal=?5 AND (p.resolved=1 OR q.resolved=1)
      AND NOT EXISTS(SELECT 1 FROM review_undos u WHERE u.answer=p.answer))SQL");
    s.integer(1,kind);s.text(2,a.batch);s.integer(3,integer(a.ordinal));s.text(4,b.batch);s.integer(5,integer(b.ordinal));return s.row();
}
// A positive decision settles a card while the relationship it saved still
// connects the same postings and allocations. Dates and acceptance can change
// on a live relationship without opening the card again.
bool review_link_still_current(sqlite3* db,std::string_view answer,const std::map<std::string,const transfers::Link*>& live_links) {
    Statement history(db,"SELECT identity,result_payload FROM review_link_history WHERE answer=?");
    history.text(1,answer);
    while(history.row()){
        const auto current=live_links.find(history.bytes(0));
        if(current==live_links.end())continue;
        const auto saved=transfer_codec::view(history.bytes(1)).link;
        if(!saved.unresolved && !saved.destination_released &&
           saved.origin.endpoint==current->second->origin.endpoint &&
           saved.destination.endpoint==current->second->destination.endpoint)return true;
    }
    return false;
}
std::string review_request(const app::ReviewAnswer& a) {
    std::string out=std::to_string(a.generation)+":"+std::to_string(static_cast<int>(a.action))+":";
    const auto field=[&](std::string_view v){out+=std::to_string(v.size())+":"+std::string(v);};
    field(a.question);for(const auto& id:a.selected)field(review_key(id));field(a.survivor?review_key(*a.survivor):"");field(a.left_allocation);field(a.right_allocation);field(a.remainder_category);out+=a.split_difference?"1":"0";if(a.automatic)out+="|auto";return out;
}
// A released placeholder and the kept payment share a bank line. Restoring either
// side first can name that line twice, so each prefix of the write has to stay valid.
bool ordered_link_writes(const std::vector<app::TransferView>& baseline,const std::vector<app::TransferView>& next,std::vector<std::size_t>& order) {
    const auto count=next.size();if(count>6)return false;
    order.clear();std::vector<char> used(count,0);
    auto search=[&](auto&& self,std::vector<app::TransferView> working)->bool {
        if(order.size()==count)return true;
        for(std::size_t index=0;index<count;++index){
            if(used[index])continue;
            auto trial=working;
            const auto found=std::find_if(trial.begin(),trial.end(),[&](const auto& value){return value.link.identity==next[index].link.identity;});
            if(found==trial.end())return false;
            *found=next[index];
            try{validate_transfer_set(trial);}catch(const transfers::TransferError&){continue;}
            used[index]=1;order.push_back(index);
            if(self(self,std::move(trial)))return true;
            order.pop_back();used[index]=0;
        }
        return false;
    };
    return search(search,baseline);
}
}
namespace {
rules::Pattern exclusion_pattern(const app::LinkExclusion& rule) {
    if(rule.field!="payee" && rule.field!="memo")fail(SQLITE_CONSTRAINT,"Choose Payee or Memo");
    if(rule.expression.empty())fail(SQLITE_CONSTRAINT,"Enter a nonempty exclusion condition");
    if(rule.regex)return rules::Pattern(rule.expression);
    std::string pattern="\\A";
    for(char c:rule.expression){if(std::string_view(R"(\.^$|()[]{}*+?)").find(c)!=std::string_view::npos)pattern+='\\';pattern+=c;}
    return rules::Pattern(pattern+"\\z");
}
bool excluded_endpoint(const app::LinkExclusion& rule,const rules::Pattern& pattern,const app::ReviewTransaction& row,std::size_t& steps) {
    if(rule.removed || (rule.account && rule.account!=row.account))return false;
    const auto matches=[&](std::string_view field){
        try{return pattern.match(field,[&]{return ++steps>1000000;}).has_value();}
        catch(const rules::RegexError& error){if(error.kind()==rules::RegexFailure::cancelled && steps>1000000)throw rules::RegexError(rules::RegexFailure::resource_limit,"Link exclusion evaluation exhausted its aggregate execution budget");throw;}
    };
    if(rule.field=="payee")return matches(row.draft.payee);
    if(matches(row.draft.memo))return true;
    for(const auto& part:row.draft.transaction.allocations())if(matches(part.memo))return true;
    return false;
}
}
namespace {
bool review_opening_balance(const imports::DraftRow& row) {
    return app::account_name_matches(row.payee,"Opening Balance") || app::account_name_matches(row.payee,"Starting Balance");
}
// Most postings have no occupied allocations. Reading either the current or
// previous graph must not allocate a map entry for each of those postings.
const std::set<std::string>& occupied_parts(const std::map<imports::Occurrence,std::set<std::string>>& entries,
                                            const imports::Occurrence& id) {
    static const std::set<std::string> empty;
    const auto found=entries.find(id);
    return found==entries.end()?empty:found->second;
}
// Raw transfer eligibility uses dates, currencies, amounts, destinations and
// allocation identities. Text exclusions are evaluated separately on every
// sheet build; ordinary memo/payee changes do not alter these candidate edges.
bool same_link_inputs(const imports::DraftRow& a,const imports::DraftRow& b) {
    if(a.date!=b.date || a.transaction.effective_total().currency()!=b.transaction.effective_total().currency() || (a.payee!=b.payee && review_opening_balance(a)!=review_opening_balance(b)))return false;
    const auto& aa=a.transaction.allocations();const auto& bb=b.transaction.allocations();
    if(aa.size()!=bb.size())return false;
    for(std::size_t i=0;i<aa.size();++i)
        if(aa[i].identity!=bb[i].identity || aa[i].amount!=bb[i].amount || aa[i].category!=bb[i].category)return false;
    return true;
}

bool uncategorized_for_review(std::string_view category) {
    return category.empty() || app::account_name_matches(category,"Uncategorized") || app::account_name_matches(category,"Uncategorised");
}
}
bool ImportStore::review_link_category(std::string_view category,std::int64_t counterpart_account) const {
    if(const auto name=transfer_name(category))return resolve_account_name(*name)==counterpart_account;
    return uncategorized_for_review(category);
}
void ImportStore::generate_explicit_transfers(app::OperationContext* context) {
    diag::Span phaseSpan(diag::Code::import_generate_transfers);
    // This helper only appends draft links inside its caller's atomic operation.
    // Reuse the working set and accepted balances; no appended draft can change
    // those balances. Full relationship validation still precedes durable commit.
    if(sqlite3_get_autocommit(impl_->db))fail(SQLITE_MISUSE,"Transfer generation requires an atomic import");
    ScopedStatements plans(impl_->db);
    GroupSelection selection(impl_->selected_account);
    auto values=all_transfers();
    auto resolved=resolved_transfers(values);
    std::map<std::int64_t,Money> starting_balances;
    Statement pending(impl_->db,"SELECT id,account_id FROM batches WHERE state=0 ORDER BY rowid");
    while(pending.row()){
        const auto batch_id=pending.bytes(0);impl_->selected_account=pending.integer(1);
        if(account().archived)continue;
        const auto info=batch(impl_->db,batch_id);
        for(std::size_t ordinal=0;ordinal<info.count;++ordinal){
            if(context)context->checkpoint("Recording explicit transfer destinations");
            const imports::Occurrence id{batch_id,ordinal};
            if(transaction_accepted(id))continue;
            const auto row=load_row(id,false);
            if(!row.draft || row.excluded_by_clear || row.matched_generated || row.review_stale || row.decision.disposition!=imports::Disposition::include)continue;
            for(const auto& part:row.draft->transaction.allocations()){
                const auto name=transfer_name(part.category);
                if(!name || part.amount.units()==0 || part.amount.units()==INT64_MIN || resolved.contains({batch_id,ordinal,part.identity}))continue;
                const auto target=resolve_account_name(*name);
                if(!target || *target==impl_->selected_account)continue;
                const auto destination=account_by_id(*target);
                if(destination.archived || destination.currency!=part.amount.currency())continue;
                const auto sequence=transfer_sequence();if(sequence==INT64_MAX)fail(SQLITE_FULL);
                const auto operation="explicit-transfer-"+std::to_string(sequence+1);
                app::TransferRequest request{};request.action=app::TransferAction::from_draft;request.link=operation;request.origin=id;request.allocation=part.identity;request.destination=*target;request.batch_revision=info.revision;request.expected_sequence=sequence;
                identifier(operation);
                require_writable_account(impl_->db,impl_->selected_account);
                require_writable_account(impl_->db,*target);
                Statement collision(impl_->db,"SELECT 1 FROM operation_registry WHERE id=? UNION ALL SELECT 1 FROM transfer_heads WHERE identity=?");collision.text(1,operation);collision.text(2,operation);if(collision.row())fail(SQLITE_CONSTRAINT,"Transfer operation identity collision");
                auto balance=starting_balances.find(impl_->selected_account);
                if(balance==starting_balances.end())balance=starting_balances.emplace(impl_->selected_account,committed_balance()).first;
                const auto before=balance->second;const Money zero(0,before.currency());
                const auto link=transfers::generate(operation,{impl_->selected_account,id,part.identity},*row.draft,
                    {*target,{"~transfer-"+operation+"-destination",0},"generated"},destination.currency,true);
                if(link.origin.state!=transfers::State::draft || link.destination.state!=transfers::State::draft)fail(SQLITE_CONSTRAINT,"Generated transfer must remain unaccepted");
                const app::TransferView generated{link,row.draft->payee,row.draft->memo,sequence+1};
                Statement event(impl_->db,"INSERT INTO transfer_events VALUES(?,?,?,?,?)");event.text(1,operation);event.integer(2,impl_->selected_account);event.blob(3,transfer_codec::encode(request));event.integer(4,0);event.integer(5,0);event.done();
                store_transfer(impl_->db,generated,sequence+1,true);
                append_financial(impl_->db,operation,app::ChangeKind::transfer,{"",0},-1,0,before,zero,before,"",sequence,catalog_sequence(impl_->db));
                values.push_back(generated);resolved.insert({batch_id,ordinal,part.identity});
                if(context)context->checkpoint("Generated transfer staged");
            }
        }
    }
    validate_transfer_set(values);
}
std::vector<app::LinkExclusion> ImportStore::link_exclusions() const {
    std::vector<app::LinkExclusion> result;
    Statement rows(impl_->db,"SELECT identity,field,expression,account,regex,removed FROM link_exclusion_events e WHERE sequence=(SELECT max(sequence) FROM link_exclusion_events WHERE identity=e.identity) ORDER BY sequence");
    while(rows.row())result.push_back({rows.bytes(0),rows.bytes(1),rows.bytes(2),rows.integer(3),rows.integer(4)!=0,rows.integer(5)!=0});
    return result;
}
void ImportStore::verify_link_exclusions() const {
    Statement events(impl_->db,"SELECT operation,identity,field,expression,account,regex,removed,generation,sequence FROM link_exclusion_events ORDER BY sequence");
    std::int64_t sequence=0;const auto generation=review_generation(impl_->db);
    while(events.row()){
        identifier(events.bytes(0));identifier(events.bytes(1));
        if(events.integer(8)!=++sequence || events.integer(7)<0 || events.integer(7)>generation)fail(SQLITE_CORRUPT,"Link exclusion history does not reconcile");
        const app::LinkExclusion rule{events.bytes(1),events.bytes(2),events.bytes(3),events.integer(4),events.integer(5)!=0,events.integer(6)!=0};
        if(rule.account)account_by_id(rule.account);
        try{const auto pattern=exclusion_pattern(rule);(void)pattern;}catch(const rules::RegexError&){fail(SQLITE_CORRUPT,"Invalid retained link exclusion");}
        Statement registered(impl_->db,"SELECT 1 FROM operation_registry WHERE id=? AND domain=6");registered.text(1,events.bytes(0));if(!registered.row())fail(SQLITE_CORRUPT);
    }
    Statement inverses(impl_->db,R"SQL(
SELECT 1 FROM review_undos u JOIN review_answers a ON a.id=u.answer
JOIN link_exclusion_events f ON f.operation=a.id
LEFT JOIN link_exclusion_events e ON e.operation=u.id||'-exclusion'
LEFT JOIN link_exclusion_events p ON p.identity=f.identity AND p.sequence=(SELECT max(sequence) FROM link_exclusion_events WHERE identity=f.identity AND sequence<f.sequence)
WHERE a.question='review-exclusion' AND (e.operation IS NULL OR e.sequence<=f.sequence OR e.identity!=f.identity
 OR e.field!=coalesce(p.field,f.field) OR e.expression!=coalesce(p.expression,f.expression)
 OR e.account!=coalesce(p.account,f.account) OR e.regex!=coalesce(p.regex,f.regex) OR e.removed!=coalesce(p.removed,1))
)SQL");
    if(inverses.row())fail(SQLITE_CORRUPT,"Transfer exclusion restoration is inconsistent");
    const auto current=link_exclusions();if(std::count_if(current.begin(),current.end(),[](const auto& rule){return !rule.removed;})>128)fail(SQLITE_CORRUPT);
}
app::LinkExclusionPreview ImportStore::preview_link_exclusion(const app::LinkExclusion& rule) const {
    identifier(rule.identity);auto pattern=exclusion_pattern(rule);(void)pattern;
    if(rule.account)account_by_id(rule.account);
    auto proposed=link_exclusions();std::erase_if(proposed,[&](const auto& r){return r.identity==rule.identity;});proposed.push_back(rule);
    if(std::count_if(proposed.begin(),proposed.end(),[](const auto& r){return !r.removed;})>128)fail(SQLITE_TOOBIG,"At most 128 active link exclusions are supported");
    const auto before=review_sheet(),after=build_review_sheet(proposed);
    const auto edges=[](const app::ReviewSheet& sheet){std::map<std::string,std::string> out;for(const auto& q:sheet.questions)if(q.kind==app::ReviewKind::link)for(std::size_t i=1;i<q.rows.size();++i){const auto& a=q.rows.front();const auto& b=q.rows[i];out.emplace(review_key(a.identity)+"/"+review_key(b.identity),a.account_name+": "+a.draft.date+" "+a.draft.payee+" ↔ "+b.account_name+": "+b.draft.date+" "+b.draft.payee);}return out;};
    const auto old=edges(before),next=edges(after);app::LinkExclusionPreview preview{before.generation,{}};
    for(const auto& [id,label]:old)if(!next.contains(id))preview.comparisons.push_back("Suppress: "+label);
    for(const auto& [id,label]:next)if(!old.contains(id))preview.comparisons.push_back("Restore: "+label);
    return preview;
}
app::ReviewReceipt ImportStore::save_link_exclusion(std::string_view operation,const app::LinkExclusion& rule,std::int64_t generation) {
    identifier(operation);identifier(rule.identity);
    Statement saved(impl_->db,"SELECT identity,field,expression,account,regex,removed,generation FROM link_exclusion_events WHERE operation=?");saved.text(1,operation);
    if(saved.row()){
        if(app::LinkExclusion{saved.bytes(0),saved.bytes(1),saved.bytes(2),saved.integer(3),saved.integer(4)!=0,saved.integer(5)!=0}!=rule || saved.integer(6)!=generation)fail(SQLITE_CONSTRAINT,"Exclusion retry changed its request");
        return {std::string(operation)};
    }
    if(generation!=review_generation(impl_->db))fail(SQLITE_CONSTRAINT,"Transactions changed; preview this exclusion again");
    preview_link_exclusion(rule);
    Atomic transaction(impl_->db);
    Statement event(impl_->db,"INSERT INTO link_exclusion_events VALUES(?,(SELECT coalesce(max(sequence),0)+1 FROM link_exclusion_events),?,?,?,?,?,?,?)");
    event.text(1,operation);event.text(2,rule.identity);event.text(3,rule.field);event.text(4,rule.expression);event.integer(5,rule.account);event.integer(6,rule.regex);event.integer(7,rule.removed);event.integer(8,generation);event.done();
    transfer_codec::Writer request;request.text(rule.identity);request.text(rule.field);request.text(rule.expression);request.number(rule.account);request.number(rule.regex);request.number(rule.removed);request.number(generation);
    const auto digest=session_snapshot::digest(request.bytes);
    record_transaction_action(operation,"review-exclusion",digest,{});
    session_snapshot::completed(impl_->db,operation,"exclusion",digest);
    finish([&]{transaction.commit();});return {std::string(operation)};
}
app::ReviewSheet ImportStore::review_sheet() const {
    diag::Span span(diag::Code::review_build);
    if(impl_->sheet_cache && impl_->sheet_changes==sqlite3_total_changes64(impl_->db))return *impl_->sheet_cache;
    auto result=build_review_sheet(link_exclusions());
    impl_->sheet_cache=result;impl_->sheet_changes=sqlite3_total_changes64(impl_->db);
    impl_->sheet_links_current=true;
    return result;
}
void ImportStore::read_review_header(app::ReviewSheet& result) const {
    result.generation=review_generation(impl_->db);
    Statement undo(impl_->db,"SELECT a.id,a.question FROM review_stack s JOIN review_answers a ON a.id=s.answer ORDER BY a.sequence DESC LIMIT 1");
    result.can_undo=undo.row() && action_head() && action_head()->id==undo.bytes(0) && undo.bytes(1)!="ledger-edit" && undo.bytes(1)!="ledger-edit-batch" && undo.bytes(1)!="ledger-delete" && undo.bytes(1)!="rules-account";
}
void ImportStore::retain_draft_sheet(const RetainedRowReads& edit) {
    if(!impl_->sheet_cache || impl_->sheet_changes!=edit.epoch || !impl_->sheet_links_current)return;
    auto& sheet=*impl_->sheet_cache;
    // An ordinary category can only remove matches. Check every changed
    // endpoint against the previous raw candidates before retaining anything.
    for(const auto& id:edit.changed) {
        const auto& draft=*impl_->reviews.at(id.batch).rows.at(id.ordinal).row.draft;
        const auto prior=impl_->link_rows.find(id);
        if(prior==impl_->link_rows.end())return;
        if(uncategorized_for_review(draft.transaction.allocations().front().category) &&
           !same_link_inputs(prior->second.draft,draft))return;
        const bool payee_changed=prior->second.draft.payee!=draft.payee;
        const bool memo_changed=prior->second.draft.memo!=draft.memo;
        if(payee_changed || memo_changed)
            for(const auto& rule:link_exclusions())
                if(!rule.removed && (!rule.account || rule.account==prior->second.account) &&
                   ((payee_changed && rule.field=="payee") || (memo_changed && rule.field=="memo")))return;
        const auto candidates=impl_->link_edges.find(id);
        if(candidates==impl_->link_edges.end() || !candidates->second.empty())return;
        for(const auto& question:sheet.questions){
            if(question.batch==id.batch && (question.ordinal==id.ordinal || question.import_revision))return;
            for(const auto& row:question.rows)if(row.identity==id)return;
        }
    }
    read_review_header(sheet);
    impl_->sheet_changes=impl_->review_changes;
}
app::ReviewSheet ImportStore::build_review_sheet(const std::vector<app::LinkExclusion>& exclusions,
                                                const std::set<imports::Occurrence>& rejected_pair,
                                                const std::vector<app::TransferView>* projected_links) const {
    ScopedStatements plans(impl_->db);
    struct Scope{Impl& state;std::int64_t selected;~Scope(){state.selected_account=selected;}} scope{*impl_,impl_->selected_account};
    // A preview can replace the candidate graph without publishing its sheet.
    impl_->sheet_links_current=false;
    app::ReviewSheet result;read_review_header(result);
    std::map<imports::Occurrence,app::ReviewTransaction> rows;
    std::set<imports::Occurrence> unresolved;
    auto all_accounts=accounts();const auto archived=archived_accounts();all_accounts.insert(all_accounts.end(),archived.begin(),archived.end());
    for(const auto& account:all_accounts){
        impl_->selected_account=account.identity;
        const auto account_batches=batches();std::map<std::string,bool> manual_batches;
        for(const auto& b:account_batches)manual_batches.emplace(b.id,b.manual);
        for(auto& row:ledger_rows(true,true,LedgerRead::review)) {
            if(row.identity.batch.starts_with("~transfer-"))continue;
            const auto [entry,inserted]=rows.emplace(row.identity,app::ReviewTransaction{row.identity,account.identity,account.name,std::move(row.draft),row.committed,manual_batches.at(row.identity.batch)?"Manually entered":""});
            if(inserted && row.repeated_payee)
                result.questions.push_back({"payee:"+review_key(row.identity),app::ReviewKind::notice,account.identity,account.name,std::string(qif::repeated_payee_warning),row.identity.batch,row.identity.ordinal,{entry->second},{},0,app::ReviewIssueAction::inspect});
        }
        for(const auto& b:account_batches)if(b.state==app::BatchState::pending || b.state==app::BatchState::captured || b.state==app::BatchState::protected_drafts){
            if(b.processing_incomplete){
                result.questions.push_back({"file:"+b.id,app::ReviewKind::correction,account.identity,account.name,"This import is unfinished.",b.id,{},{},{},0,app::ReviewIssueAction::resume,b.revision});
                continue;
            }
            const auto parsed=parsed_source(b.id);
            if(parsed.diagnostic)result.questions.push_back({"file:"+b.id,app::ReviewKind::correction,account.identity,account.name,
                "The imported file could not be fully read. "+std::string(qif::message(*parsed.diagnostic))+" Unread records are excluded from the balance. Use Undo import to check whether you can remove this import.",b.id,{},{},{},0,app::ReviewIssueAction::view_source});
            std::set<std::size_t> accepted;
            Statement accepted_rows(impl_->db,"SELECT ordinal FROM accepted_transactions WHERE batch=?");accepted_rows.text(1,b.id);
            while(accepted_rows.row())accepted.insert(static_cast<std::size_t>(accepted_rows.integer(0)));
            for(std::size_t i=0;i<parsed.records.size();++i){
                if(accepted.contains(i))continue;
                const imports::Occurrence id{b.id,i};const auto row=load_row(id,false);
                if(row.excluded_by_clear)continue;
                if(!row.draft){
                    const bool can_repair=row.source.repairable && b.state==app::BatchState::pending && !account.archived;
                    auto reason="Record "+std::to_string(i+1)+". ";
                    if(row.source.diagnostic)reason+=std::string(qif::message(*row.source.diagnostic))+" ";
                    reason+=can_repair?"Enter valid values to add this record to the ledger.":"This record is excluded from the balance. Use Undo import to check whether you can remove this import.";
                    result.questions.push_back({"repair:"+review_key(id),app::ReviewKind::correction,account.identity,account.name,std::move(reason),b.id,i,{},{},0,
                        can_repair?app::ReviewIssueAction::repair:app::ReviewIssueAction::view_source});
                    continue;
                }
                if(row.decision.disposition==imports::Disposition::unresolved || row.review_stale){
                    unresolved.insert(id);
                    // A duplicate is hidden from the ledger, so the question has to carry the transaction itself.
                    if(!rows.contains(id))rows.emplace(id,app::ReviewTransaction{id,account.identity,account.name,*row.draft,false,manual_batches.at(b.id)?"Manually entered":""});
                }
            }
        }
    }
    // A partial decision leaves the unselected comparison outstanding even if
    // those rows were clean in their original import. A later explicit answer
    // retires that pending intent; undoing it exposes the remainder again.
    std::map<std::string,std::vector<imports::Occurrence>> remainders;
    Statement pending_choices(impl_->db,R"SQL(SELECT p.answer,p.batch,p.ordinal
      FROM review_choices p JOIN review_answers a ON a.id=p.answer
      WHERE p.kind=0 AND p.resolved=0 AND a.action<>0
      AND NOT EXISTS(SELECT 1 FROM review_undos u WHERE u.answer=p.answer)
      AND NOT EXISTS(SELECT 1 FROM review_choices n JOIN review_answers na ON na.id=n.answer
        WHERE n.kind=0 AND n.resolved=1 AND n.batch=p.batch AND n.ordinal=p.ordinal
        AND na.action<>0 AND na.sequence>a.sequence AND NOT EXISTS(SELECT 1 FROM review_undos nu WHERE nu.answer=n.answer)))SQL");
    while(pending_choices.row()){
        imports::Occurrence id{pending_choices.bytes(1),static_cast<std::size_t>(pending_choices.integer(2))};
        if(rows.contains(id))remainders[pending_choices.bytes(0)].push_back(std::move(id));
    }
    for(const auto& [answer,remaining]:remainders)if(remaining.size()>1)unresolved.insert(remaining.begin(),remaining.end());
    // Candidate edges use the existing source comparison rule. Connected groups
    // expose ambiguity without claiming that transitive candidates are identical.
    std::map<imports::Occurrence,std::set<imports::Occurrence>> graph;
    // Load immutable comparison facts once, not once per possible pair. Check
    // the engine predicate before querying persisted human decisions.
    std::map<imports::Occurrence,qif::Record> comparison_sources;
    std::set<std::string> unresolved_batches;for(const auto& id:unresolved)unresolved_batches.insert(id.batch);
    for(const auto& [id,view]:rows)if(unresolved_batches.contains(id.batch)){impl_->selected_account=view.account;comparison_sources.emplace(id,load_row(id,false).source);}
    for(const auto& id:unresolved){
        const auto it=rows.find(id);if(it==rows.end())continue;
        impl_->selected_account=it->second.account;
        const auto row=load_row(id,true);
        for(const auto& other:row.candidates)if(rows.contains(other) && !review_pair(impl_->db,0,id,other)){
            graph[id].insert(other);graph[other].insert(id);
        }
        // Candidate lookup historically omits same-import peers. Include them
        // only for a record already flagged as uncertain by the importer.
        // Every possible peer here belongs to a batch in unresolved_batches.
        // All other batches were covered by the candidate lookup above.
        for(const auto& [other,source]:comparison_sources)if(other!=id && (other.batch==id.batch || unresolved.contains(other)) && rows.at(other).account==it->second.account){
            if(imports::candidate_basis(row.source,source) && !review_pair(impl_->db,0,id,other)){graph[id].insert(other);graph[other].insert(id);}
        }
    }
    // One-day review pass. Same-day groups stay sealed unless a new row missed
    // them, is older than the newest accepted original date in the account, and
    // sits one day from that group. The group then takes other ungrouped
    // same-amount rows within one day of its members, once. A chain of
    // consecutive days does not become one question. Automatic recognition is
    // unchanged.
    auto source_for=[&](const imports::Occurrence& id){
        auto found=comparison_sources.find(id);
        if(found==comparison_sources.end()){impl_->selected_account=rows.at(id).account;found=comparison_sources.emplace(id,load_row(id,false).source).first;}
        return found->second;
    };
    auto neighboring=[&](const qif::Record& source,std::int64_t account,const imports::Occurrence& self){
        std::vector<imports::Occurrence> hits;
        if(!source.original_amount || source.date.empty() || source.format=="manual")return hits;
        const std::optional<std::string> days[]={imports::shift_calendar_date(source.date,-1),imports::shift_calendar_date(source.date,1)};
        for(const auto& day:days){
            if(!day)continue;
            Statement query(impl_->db,R"SQL(SELECT r.batch,r.ordinal FROM batches b
              JOIN records r ON r.batch=b.id JOIN versions v ON v.batch=r.batch AND v.ordinal=r.ordinal
              JOIN source_occurrences o ON o.batch=r.batch AND o.ordinal=r.ordinal
              WHERE b.account_id=? AND b.state IN(0,1,4)
                AND v.revision=(SELECT max(revision) FROM versions WHERE batch=r.batch AND ordinal=r.ordinal)
                AND v.decision IN(0,1) AND o.diagnostic IS NULL AND o.original_units=? AND o.original_date=?)SQL");
            query.integer(1,account);query.integer(2,source.original_amount->units());query.text(3,*day);
            while(query.row()){
                imports::Occurrence other{query.bytes(0),static_cast<std::size_t>(query.integer(1))};
                if(other==self || !rows.contains(other) || review_pair(impl_->db,0,self,other))continue;
                const auto candidate=source_for(other);
                if(imports::adjacent_day_basis(source,candidate))hits.push_back(other);
            }
        }
        return hits;
    };
    auto link=[&](const imports::Occurrence& left,const imports::Occurrence& right){if(left!=right && rows.contains(left) && rows.contains(right) && !review_pair(impl_->db,0,left,right)){graph[left].insert(right);graph[right].insert(left);}};
    std::map<imports::Occurrence,std::size_t> same_day_component;
    std::vector<std::vector<imports::Occurrence>> same_day_groups;
    for(const auto& [id,neighbors]:graph){
        if(neighbors.empty() || same_day_component.contains(id))continue;
        const auto index=same_day_groups.size();
        std::vector<imports::Occurrence> pending{id},members;same_day_component.emplace(id,index);
        while(!pending.empty()){const auto next=pending.back();pending.pop_back();members.push_back(next);for(const auto& other:graph[next])if(!same_day_component.contains(other)){same_day_component.emplace(other,index);pending.push_back(other);}}
        same_day_groups.push_back(std::move(members));
    }
    std::map<imports::Occurrence,std::size_t> attached;
    std::vector<imports::Occurrence> free_orphans;
    std::optional<std::map<std::int64_t,std::string>> newest_accepted;
    for(const auto& id:unresolved){
        if(!rows.contains(id) || same_day_component.contains(id))continue;
        const auto source=source_for(id);
        if(source.date.empty())continue;
        if(!newest_accepted){
            newest_accepted.emplace();
            Statement frontier(impl_->db,R"SQL(SELECT b.account_id,max(o.original_date) FROM accepted_transactions a
                JOIN batches b ON b.id=a.batch JOIN source_occurrences o ON o.batch=a.batch AND o.ordinal=a.ordinal
                WHERE o.original_date<>'' GROUP BY b.account_id)SQL");
            while(frontier.row())newest_accepted->emplace(frontier.integer(0),frontier.bytes(1));
        }
        const auto frontier=newest_accepted->find(rows.at(id).account);
        if(frontier==newest_accepted->end() || source.date>=frontier->second)continue;
        const auto hits=neighboring(source,rows.at(id).account,id);
        std::set<std::size_t> groups;
        for(const auto& hit:hits){const auto found=same_day_component.find(hit);if(found!=same_day_component.end())groups.insert(found->second);}
        if(groups.empty()){free_orphans.push_back(id);continue;}
        const auto keep=*groups.begin();
        for(const auto group:groups)if(group!=keep){
            for(const auto& member:same_day_groups[group])same_day_component[member]=keep;
            same_day_groups[keep].insert(same_day_groups[keep].end(),same_day_groups[group].begin(),same_day_groups[group].end());
            same_day_groups[group].clear();
            for(auto& [orphan,assigned]:attached)if(assigned==group)assigned=keep;
        }
        attached[id]=keep;
    }
    std::set<imports::Occurrence> free_orphans_only(free_orphans.begin(),free_orphans.end());
    for(const auto& id:free_orphans)for(const auto& hit:neighboring(source_for(id),rows.at(id).account,id))if(free_orphans_only.contains(hit) || (!same_day_component.contains(hit) && !attached.contains(hit)))link(id,hit);
    std::set<std::size_t> widened;for(const auto& [id,group]:attached)widened.insert(group);
    for(const auto group:widened){
        if(same_day_groups[group].empty())continue;
        std::vector<imports::Occurrence> centers=same_day_groups[group];
        for(const auto& [id,assigned]:attached)if(assigned==group)centers.push_back(id);
        std::set<imports::Occurrence> extras;
        for(const auto& center:centers)for(const auto& hit:neighboring(source_for(center),rows.at(center).account,center))if(!same_day_component.contains(hit) && !attached.contains(hit))extras.insert(hit);
        for(const auto& hit:extras)for(const auto& center:centers)if(imports::adjacent_day_basis(source_for(center),source_for(hit))){link(center,hit);break;}
        for(const auto& [id,assigned]:attached)if(assigned==group)link(id,same_day_groups[group].front());
    }
    for(const auto& [answer,remaining]:remainders){
        (void)answer;
        for(std::size_t i=0;i<remaining.size();++i)for(std::size_t j=i+1;j<remaining.size();++j){
            if(!rows.contains(remaining[i]) || !rows.contains(remaining[j]) || review_pair(impl_->db,0,remaining[i],remaining[j]))continue;
            const auto basis=imports::candidate_basis(source_for(remaining[i]),source_for(remaining[j]),imports::MatchContext::confirmed_decision);
            if(basis==imports::MatchBasis::uncertain_date || basis==imports::MatchBasis::same_date_amount || basis==imports::MatchBasis::same_source_fields || basis==imports::MatchBasis::same_fitid)link(remaining[i],remaining[j]);
        }
    }
    std::map<std::string,std::int64_t> import_orders;Statement orders(impl_->db,"SELECT batch,min(sequence) FROM records GROUP BY batch");while(orders.row())import_orders.emplace(orders.bytes(0),orders.integer(1));
    std::set<imports::Occurrence> protected_rows;
    for(const auto& value:all_transfers())for(const auto* side:{&value.link.origin,&value.link.destination}){
        if(side->state==transfers::State::removed)continue;
        if(!value.link.unresolved || local_side(*side))protected_rows.insert(side->endpoint.entry);
        if(!value.link.unresolved){if(side->attached_evidence)protected_rows.insert(side->attached_evidence->endpoint.entry);if(side->proposed_evidence)protected_rows.insert(side->proposed_evidence->endpoint.entry);}
    }
    Statement generated_rows(impl_->db,"SELECT batch,ordinal FROM generated_source_matches");
    while(generated_rows.row())protected_rows.insert({generated_rows.bytes(0),static_cast<std::size_t>(generated_rows.integer(1))});
    for(auto& [id,row]:rows)if(graph.contains(id) && !graph.at(id).empty()){
        row.duplicate_candidates.assign(graph[id].begin(),graph[id].end());
        row.transfer_linked=protected_rows.contains(id);
        row.import_order=import_orders.at(id.batch);
    }
    std::set<imports::Occurrence> visited,duplicate_rows;
    for(const auto& id:unresolved){
        if(!rows.contains(id) || visited.contains(id))continue;
        if(graph[id].empty()){
            const auto loaded=load_row(id,false);
            if(loaded.decision.disposition==imports::Disposition::include)continue;
            // A one-day row that this pass deliberately left outside a question
            // stays an ordinary transaction. A same-day decision with no live
            // partner still needs correction.
            if(!loaded.decision.duplicate_of && loaded.source.fitid.empty() && !neighboring(loaded.source,rows.at(id).account,id).empty())continue;
        }
        std::vector<imports::Occurrence> pending{id};visited.insert(id);std::vector<app::ReviewTransaction> members;
        while(!pending.empty()) {const auto next=pending.back();pending.pop_back();members.push_back(rows.at(next));duplicate_rows.insert(next);for(const auto& neighbor:graph[next])if(visited.insert(neighbor).second)pending.push_back(neighbor);}
        std::sort(members.begin(),members.end(),[](const auto& a,const auto& b){return a.identity<b.identity;});
        const auto& first=members.front();
        const bool dates_differ=members.size()>1 && std::any_of(members.begin(),members.end(),[&](const auto& row){return row.draft.date!=first.draft.date;});
        result.questions.push_back({"same:"+review_key(first.identity),members.size()>1?app::ReviewKind::same:app::ReviewKind::correction,first.account,first.account_name,members.size()>1?(dates_differ?"Are these the same? Dates differ.":"Are these the same?"):duplicate_decision_warning,first.identity.batch,first.identity.ordinal,std::move(members)});
        if(result.questions.back().kind==app::ReviewKind::correction)result.questions.back().issue_action=app::ReviewIssueAction::decide_duplicate;
    }
    std::set<imports::Occurrence> suppressed;
    std::size_t exclusion_comparisons=0,compiled_bytes=0,exclusion_steps=0;
    for(const auto& rule:exclusions)if(!rule.removed){
        const auto pattern=exclusion_pattern(rule);compiled_bytes+=pattern.compiled_bytes();
        if(compiled_bytes>16*1024*1024)fail(SQLITE_TOOBIG,"Link exclusions exceed the compiled pattern memory budget");
        for(const auto& [id,row]:rows)if(!suppressed.contains(id) && (!rule.account || rule.account==row.account)){
            exclusion_comparisons+=rule.field=="payee"?1:1+row.draft.transaction.allocations().size();
            if(exclusion_comparisons>1000000)fail(SQLITE_TOOBIG,"Link exclusion evaluation exceeds one million field comparisons");
            if(excluded_endpoint(rule,pattern,row,exclusion_steps))suppressed.insert(id);
        }
    }
    // Candidate dates are indexed so equal amounts years apart are never visited.
    // Financial linking still requires the existing explicit command.
    std::set<imports::Occurrence> linked;
    std::map<imports::Occurrence,std::set<std::string>> occupied;
    std::map<imports::Occurrence,std::string> repair_origins;
    const auto occupy=[&](const transfers::Endpoint& endpoint){occupied[endpoint.entry].insert(endpoint.allocation);};
    const auto relationships=projected_links?*projected_links:all_transfers();
    std::map<std::string,const transfers::Link*> live_review_links;
    for(const auto& v:relationships)if(!v.link.unresolved && !v.link.destination_released && v.link.origin.state!=transfers::State::removed && v.link.destination.state!=transfers::State::removed){
        if((v.link.origin.independent_evidence || v.link.origin.ledger_entry) &&
           (v.link.destination.independent_evidence || v.link.destination.ledger_entry))
            live_review_links.emplace(v.link.identity,&v.link);
        if((v.link.origin.independent_evidence || v.link.origin.ledger_entry) && !v.link.destination.independent_evidence && !v.link.destination.ledger_entry && !v.link.destination.attached_evidence && !v.link.destination.proposed_evidence)repair_origins.emplace(v.link.origin.endpoint.entry,"Replaces the generated counterpart; the selected transaction stays.");
        else {
            for(const auto* side:{&v.link.origin,&v.link.destination}){
                occupy(side->endpoint);if(side->attached_evidence)occupy(side->attached_evidence->endpoint);if(side->proposed_evidence)occupy(side->proposed_evidence->endpoint);
            }
        }
    }
    using DateIndex=std::pair<std::string,int>;
    struct DatedRow {
        const app::ReviewTransaction& row;
        const std::set<std::string>& occupied_allocations;
        int day;
        std::optional<bool> opening_balance;

        bool is_opening_balance() {
            if(!opening_balance)opening_balance=review_opening_balance(row.draft);
            return *opening_balance;
        }
    };
    std::map<imports::Occurrence,DatedRow> dated_rows;
    std::map<DateIndex,std::vector<DatedRow*>> dated;
    for(const auto& [id,row]:rows){
        const auto& used=occupied_parts(occupied,id);
        const auto& parts=row.draft.transaction.allocations();
        if(std::all_of(parts.begin(),parts.end(),[&](const auto& allocation){return used.contains(allocation.identity);}))linked.insert(id);
        const auto day=imports::posting_distance("0001-01-01",row.draft.date);
        auto& indexed=dated_rows.emplace(id,DatedRow{row,used,day,{}}).first->second;
        dated[{row.draft.transaction.effective_total().currency().definition_id(),day}].push_back(&indexed);
    }
    // Raw eligibility depends only on current financial fields and resolved aliases.
    // Re-evaluate both the old and new date neighborhoods after a mutation. Saved
    // decisions, relationships and exclusions are presentation filters on these
    // edges, so changing those cannot make a stale financial pair eligible.
    std::string alias_stamp;
    for(const auto& alias:account_aliases())alias_stamp+=std::to_string(alias.account)+":"+std::to_string(alias.name.size())+":"+alias.name;
    std::set<imports::Occurrence> affected;
    const auto neighborhood=[&](const app::ReviewTransaction& row){
        const auto day=imports::posting_distance("0001-01-01",row.draft.date);const auto currency=row.draft.transaction.effective_total().currency().definition_id();
        for(auto bucket=dated.lower_bound({currency,day-7});bucket!=dated.end() && bucket->first.first==currency && bucket->first.second<=day+7;++bucket)
            for(const auto* candidate:bucket->second)affected.insert(candidate->row.identity);
    };
    if(alias_stamp!=impl_->link_alias_stamp){for(const auto& [id,row]:rows){(void)row;affected.insert(id);}}
    else {
        for(const auto& [id,row]:rows){
            const auto old=impl_->link_rows.find(id);
            if(old==impl_->link_rows.end() || old->second.account!=row.account || !same_link_inputs(old->second.draft,row.draft) ||
               occupied_parts(impl_->link_occupied,id)!=occupied_parts(occupied,id)){
                neighborhood(row);
                if(old!=impl_->link_rows.end())neighborhood(old->second);
            }
        }
        for(const auto& [id,row]:impl_->link_rows)if(!rows.contains(id))neighborhood(row);
    }
    auto edges=impl_->link_edges;
    std::erase_if(edges,[&](const auto& entry){return !rows.contains(entry.first);});
    // Category labels and account aliases are fixed for this read. Resolve
    // each label and counterpart once while the current row images are alive.
    std::map<std::pair<std::string_view,std::int64_t>,bool> category_eligibility;
    const auto allows_account=[&](std::string_view category,std::int64_t counterpart){
        if(category.empty())return true;
        const auto key=std::pair{category,counterpart};
        const auto found=category_eligibility.find(key);
        if(found!=category_eligibility.end())return found->second;
        const bool eligible=review_link_category(category,counterpart);
        if(category_eligibility.size()<4096)category_eligibility.emplace(key,eligible);
        return eligible;
    };
    for(const auto& id:affected){
        auto& origin=dated_rows.at(id);
        const auto& left=origin.row;auto& matches=edges[id];matches.clear();
        if(origin.is_opening_balance())continue;
        const auto day=origin.day;const auto currency=left.draft.transaction.effective_total().currency().definition_id();
        for(auto bucket=dated.lower_bound({currency,day-7});bucket!=dated.end() && bucket->first.first==currency && bucket->first.second<=day+7;++bucket)for(auto* candidate:bucket->second){
            if(matches.size()>4096)break;
            const auto& right=candidate->row;if(right.account==left.account || candidate->is_opening_balance())continue;
            bool eligible=false,difference=false;
            for(const auto& a:left.draft.transaction.allocations())for(const auto& b:right.draft.transaction.allocations()){
                if(origin.occupied_allocations.contains(a.identity) || candidate->occupied_allocations.contains(b.identity) ||
                   !allows_account(a.category,right.account) || !allows_account(b.category,left.account))continue;
                const auto& outgoing=a.amount.units()<0?a:b;const auto target=a.amount.units()<0?right.account:left.account;
                const auto name=transfer_name(outgoing.category);const auto destination=name?resolve_account_name(*name):std::optional<std::int64_t>{};
                if(destination && *destination!=target)continue;
                if(imports::link_amount_candidate(a.amount,b.amount,destination==target)){
                    eligible=true;difference|=a.amount.units()==INT64_MIN || b.amount.units()==INT64_MIN || a.amount.units()!=-b.amount.units();
                }
            }
            if(eligible)matches.emplace(right.identity,difference);
        }
    }
    std::map<std::string,bool> current_review_answers;
    enum class PairDecision { open, linked, rejected };
    const auto pair_decision=[&](const imports::Occurrence& a,const imports::Occurrence& b){
        Statement decisions(impl_->db,R"SQL(
SELECT answer.id,answer.action,answer.question FROM review_choices p
JOIN review_choices q ON q.answer=p.answer AND q.kind=p.kind
JOIN review_answers answer ON answer.id=p.answer
WHERE p.kind=1 AND p.batch=?1 AND p.ordinal=?2 AND q.batch=?3 AND q.ordinal=?4
AND (p.resolved=1 OR q.resolved=1) AND answer.action IN(?5,?6)
AND NOT EXISTS(SELECT 1 FROM review_undos u WHERE u.answer=answer.id)
ORDER BY answer.sequence DESC
)SQL");
        decisions.text(1,a.batch);decisions.integer(2,integer(a.ordinal));
        decisions.text(3,b.batch);decisions.integer(4,integer(b.ordinal));
        decisions.integer(5,static_cast<int>(app::ReviewAction::not_linked));
        decisions.integer(6,static_cast<int>(app::ReviewAction::link));
        // A saved override supersedes older rejections for these two occurrences.
        // An undone override is filtered out above, exposing the old decision again.
        bool overridden=false,rejected=false;
        while(decisions.row()){
            if(decisions.integer(1)==static_cast<int>(app::ReviewAction::not_linked)){
                rejected|=!overridden;
                continue;
            }
            overridden|=decisions.bytes(2)==app::rejected_transfer_merge_question;
            auto [cached,inserted]=current_review_answers.try_emplace(decisions.bytes(0),false);
            if(inserted)cached->second=review_link_still_current(impl_->db,cached->first,live_review_links);
            if(cached->second)return PairDecision::linked;
        }
        return rejected?PairDecision::rejected:PairDecision::open;
    };
    const auto outgoing=[](const app::ReviewTransaction& row){
        return std::any_of(row.draft.transaction.allocations().begin(),row.draft.transaction.allocations().end(),[](const auto& part){return part.amount.units()<0;});
    };
    const auto prefer_origin=[&](const app::ReviewTransaction& a,const app::ReviewTransaction& b){
        const bool a_out=outgoing(a),b_out=outgoing(b);
        return a_out!=b_out?a_out:a.identity<b.identity;
    };
    std::map<imports::Occurrence,std::size_t> link_sources;
    for(const auto& [id,left]:rows){
        if(!rejected_pair.empty() && !rejected_pair.contains(id))continue;
        if(suppressed.contains(id) || linked.contains(id) || duplicate_rows.contains(id) || (left.committed && !repair_origins.contains(id)))continue;
        auto source=left;if(repair_origins.contains(id))source.note=repair_origins.at(id);
        std::vector<app::ReviewTransaction> candidates{source};
        const auto found=edges.find(id);
        if(found!=edges.end() && found->second.size()>4096){result.questions.push_back({"many-links:"+review_key(id),app::ReviewKind::correction,left.account,left.account_name,"More than 4096 transactions could match. Select the transfer manually in the ledger.",id.batch,id.ordinal,{left},{},0,app::ReviewIssueAction::inspect});continue;}
        if(found!=edges.end())for(const auto& [other,difference]:found->second){
            const auto target=rows.find(other);if(target==rows.end())continue;const auto& right=target->second;
            if(!rejected_pair.empty() && !rejected_pair.contains(other))continue;
            if(suppressed.contains(other) || linked.contains(other) || duplicate_rows.contains(other))continue;
            if(repair_origins.contains(other) && !repair_origins.contains(id))continue;
            if(!right.committed && !repair_origins.contains(id) && !prefer_origin(left,right))continue;
            const auto decision=pair_decision(id,other);
            if(decision!=(rejected_pair.empty()?PairDecision::open:PairDecision::rejected))continue;
            auto candidate=right;
            candidate.note=(difference?"Explicit transfer destination; outgoing difference at most 4%; ":"Equal opposite allocation amounts; ")+std::to_string(std::abs(dated_rows.at(id).day-dated_rows.at(other).day))+" calendar day(s) apart";
            if(repair_origins.contains(other))candidate.note+=". "+repair_origins.at(other);
            std::size_t exact_pairs=0;
            for(const auto& a:left.draft.transaction.allocations())for(const auto& b:right.draft.transaction.allocations()){
                if(occupied_parts(occupied,id).contains(a.identity) || occupied_parts(occupied,other).contains(b.identity) || !review_link_category(a.category,right.account) || !review_link_category(b.category,left.account))continue;
                if(a.amount.units()==INT64_MIN || b.amount.units()==INT64_MIN || a.amount.units()!=-b.amount.units() || !imports::link_amount_candidate(a.amount,b.amount,false))continue;
                ++exact_pairs;
                candidate.suggested_left_allocation=a.identity;
                candidate.suggested_right_allocation=b.identity;
            }
            if(exact_pairs!=1){candidate.suggested_left_allocation.clear();candidate.suggested_right_allocation.clear();}
            candidates.push_back(std::move(candidate));
        }
        if(candidates.size()>1){link_sources.emplace(id,result.questions.size());result.questions.push_back({"link:"+review_key(id),app::ReviewKind::link,left.account,left.account_name,"Does this link with any of these?",id.batch,id.ordinal,std::move(candidates)});}
    }
    // Remove reciprocal choices only after both directions pass the existing
    // eligibility filters. A card can still have choices found only from its side.
    for(const auto& [id,index]:link_sources){
        auto& choices=result.questions[index].rows;
        const auto& origin=choices.front();
        choices.erase(std::remove_if(choices.begin()+1,choices.end(),[&](const auto& candidate){
            const auto reverse=link_sources.find(candidate.identity);
            if(reverse==link_sources.end() || prefer_origin(origin,candidate))return false;
            // Candidate rows are in occurrence order. Preferred copies are never removed.
            const auto& other=result.questions[reverse->second].rows;
            const auto match=std::lower_bound(other.begin()+1,other.end(),id,
                [](const auto& row,const auto& identity){return row.identity<identity;});
            return match!=other.end() && match->identity==id;
        }),choices.end());
    }
    std::erase_if(result.questions,[](const auto& q){return q.kind==app::ReviewKind::link && q.rows.size()==1;});
    const auto retain_link_inputs=[&]{
        impl_->link_rows=std::move(rows);
        impl_->link_edges=std::move(edges);
        impl_->link_alias_stamp=std::move(alias_stamp);
        impl_->link_occupied=std::move(occupied);
    };
    if(!rejected_pair.empty()){retain_link_inputs();return result;}
    for(const auto& value:relationships){
        const auto& link=value.link;
        if(link.unresolved || link.destination_released || link.destination.state==transfers::State::removed || link.destination.independent_evidence || link.destination.ledger_entry || link.destination.attached_evidence || link.destination.proposed_evidence || link.destination.accepted_unmatched)continue;
        const auto row=rows.find(link.origin.endpoint.entry);if(row==rows.end())continue;
        const auto message="Transfer recorded in "+account_by_id(link.destination.endpoint.account).name+"; bank transaction not yet matched";
        auto question=std::find_if(result.questions.begin(),result.questions.end(),[&](const auto& q){return q.kind==app::ReviewKind::link && !q.rows.empty() && q.rows.front().identity==row->first && q.waiting_link.empty();});
        if(question!=result.questions.end()){question->reason=message;question->waiting_link=link.identity;}
        else if(std::any_of(result.questions.begin(),result.questions.end(),[&](const auto& q){return q.kind==app::ReviewKind::link && q.rows.size()>1 && std::any_of(q.rows.begin(),q.rows.end(),[&](const auto& candidate){return candidate.identity==row->first;});}))continue;
        else result.questions.push_back({"waiting:"+link.identity,app::ReviewKind::link,row->second.account,row->second.account_name,message,row->first.batch,row->first.ordinal,{row->second},link.identity,link.destination.endpoint.account});
    }
    const auto acceptance=acceptance_review();
    for(const auto& warning:acceptance.warnings){
        if(warning.missing_destination)continue;
        if(warning.reason=="This transfer has not been matched to an imported transaction.")continue;
        if(warning.ordinal && (duplicate_rows.contains({warning.batch,*warning.ordinal}) || link_sources.contains({warning.batch,*warning.ordinal})))continue;
        if(warning.reason=="Review possible duplicates before committing")continue;
        const auto account=account_by_id(warning.account);
        const auto key="issue:"+std::to_string(warning.account)+":"+warning.batch+":"+(warning.ordinal?std::to_string(*warning.ordinal):"opening");
        if(std::any_of(result.questions.begin(),result.questions.end(),[&](const auto& q){return q.key==key;}))continue;
        auto action=app::ReviewIssueAction::none;
        if(!warning.category_source.empty())action=app::ReviewIssueAction::choose_categories;
        else if(warning.ordinal)action=warning.reason=="Invalid duplicate relationship" || warning.reason==duplicate_decision_warning
            ?app::ReviewIssueAction::decide_duplicate:app::ReviewIssueAction::inspect;
        result.questions.push_back({key,app::ReviewKind::correction,account.identity,account.name,warning.reason,warning.batch,warning.ordinal,{},{},0,action,0,warning.category_source});
    }
    std::stable_sort(result.questions.begin(),result.questions.end(),[](const auto& a,const auto& b){return a.account<b.account;});
    retain_link_inputs();
    return result;
}
app::ReviewSheet ImportStore::preview_rejected_transfer_merge(const std::vector<imports::Occurrence>& selected) const {
    if(selected.size()!=2)return {};
    const auto extra=[](const imports::Occurrence& id){return id.batch.starts_with("~transfer-");};
    if(extra(selected[0])==extra(selected[1]))return {};
    const auto& created=extra(selected[0])?selected[0]:selected[1];
    const auto& bank=extra(selected[0])?selected[1]:selected[0];
    if(account_for_batch(bank.batch).identity!=impl_->selected_account)return {};
    for(const auto& value:all_transfers()){
        const auto& link=value.link;
        if(link.destination.endpoint.entry==created && link.destination.endpoint.account==impl_->selected_account &&
           !link.unresolved && !link.destination_released && link.destination.state!=transfers::State::removed)
            return rejected_transfer_merge({link.origin.endpoint.entry,bank},&created);
    }
    return {};
}
app::ReviewSheet ImportStore::rejected_transfer_merge(const std::set<imports::Occurrence>& pair,
                                                     const imports::Occurrence* extra) const {
    if(pair.size()!=2)return {};
    auto sheet=build_review_sheet(link_exclusions(),pair);
    const auto relationships=all_transfers();
    for(auto& question:sheet.questions){
        if(question.kind!=app::ReviewKind::link || question.rows.size()!=2)continue;
        const auto& left=question.rows[0];
        const auto& right=question.rows[1];
        if(right.suggested_left_allocation.empty() || right.suggested_right_allocation.empty() ||
           batch(impl_->db,left.identity.batch).manual || batch(impl_->db,right.identity.batch).manual)continue;
        bool replaces_extra=false;
        for(const auto& value:relationships){
            const auto& link=value.link;
            if(link.unresolved || link.destination_released || link.origin.state==transfers::State::removed ||
               link.destination.state==transfers::State::removed)continue;
            const auto& endpoint=link.origin.endpoint;
            if(!(endpoint.entry==left.identity && endpoint.allocation==right.suggested_left_allocation) &&
               !(endpoint.entry==right.identity && endpoint.allocation==right.suggested_right_allocation))continue;
            const auto& destination=link.destination;
            if(link.preserved_amounts || destination.independent_evidence || destination.ledger_entry || destination.manually_entered || destination.attached_evidence ||
               destination.proposed_evidence || destination.accepted_unmatched || destination.state!=transfers::State::draft)return {};
            const auto& bank=endpoint.entry==left.identity?right:left;
            if(destination.endpoint.account!=bank.account)return {};
            if(!extra || destination.endpoint.entry==*extra)replaces_extra=true;
        }
        if(!replaces_extra)continue;
        question.key=app::rejected_transfer_merge_question;
        return {sheet.generation,{std::move(question)}};
    }
    return {};
}
std::optional<app::ReviewReceipt> ImportStore::review_outcome(std::string_view operation) const {
    if(!impl_->composing_rule_save && !impl_->undo_joined && !sqlite3_get_autocommit(impl_->db))throw app::OperationOutcomeUnknown();
    Statement s(impl_->db,"SELECT id FROM review_answers WHERE id=?1 UNION ALL SELECT id FROM review_undos WHERE id=?1 UNION ALL SELECT operation FROM link_exclusion_events WHERE operation=?1 UNION ALL SELECT id FROM command_completions WHERE id=?1 AND domain IN('editor','selection','save-apply')");s.text(1,operation);if(!s.row())return {};Statement links(impl_->db,"SELECT count(*) FROM review_answers WHERE action=2 AND question=?");links.text(1,"batch-child:"+std::string(operation));if(!links.row())fail(SQLITE_CORRUPT);
    return app::ReviewReceipt{std::string(operation),static_cast<std::size_t>(links.integer(0))};
}
imports::DraftRow ImportStore::review_draft(const imports::Occurrence& id,std::int64_t revision,bool historical_currency) const {
    const auto original=load_row(id,false).source;
    const auto currency=historical_currency?version_currency(impl_->db,id.batch,integer(id.ordinal),revision):account_for_batch(id.batch).currency;
    Statement s(impl_->db,"SELECT date,payee,memo,total FROM versions WHERE batch=? AND ordinal=? AND revision=?");s.text(1,id.batch);s.integer(2,integer(id.ordinal));s.integer(3,revision);if(!s.row())fail(SQLITE_CORRUPT);
    std::vector<Allocation> allocations;
    Statement aa(impl_->db,"SELECT category,memo,units FROM allocations WHERE batch=? AND ordinal=? AND revision=? ORDER BY position");aa.text(1,id.batch);aa.integer(2,integer(id.ordinal));aa.integer(3,revision);
    while(aa.row())allocations.push_back({aa.bytes(0),aa.bytes(1),Money(aa.integer(2),currency)});
    imports::DraftRow draft{s.bytes(0),s.bytes(1),s.bytes(2),Transaction::repaired_import(original.original_amount,Money(s.integer(3),currency),std::move(allocations),original.source_currency && *original.source_currency!=currency)};
    load_metadata(impl_->db,id,revision,draft,false);return draft;
}
void ImportStore::write_review_row(std::string_view answer,std::string_view child,const imports::Occurrence& id,const imports::DraftRow& draft,const imports::Decision& decision,bool active,bool undoing,bool fresh_review,std::optional<std::int64_t> applied_ruleset,std::optional<Money> unchanged_balance,Money* running_balance,const app::CommittedEntry* known_current,const ReviewRestore* known_restore) {
    impl_->selected_account=account_for_batch(id.batch).identity;require_writable_account(impl_->db,impl_->selected_account);
    const bool committed=transaction_accepted(id);std::int64_t prior,result;
    const auto loaded_current=committed && !known_current?std::optional<app::CommittedEntry>{committed_entry(id)}:std::nullopt;
    const auto* current_entry=known_current?known_current:loaded_current?&*loaded_current:nullptr;
    const auto source=committed?current_entry->source:load_row(id,false).source;
    imports::validate_draft(source,draft,source.source_currency && *source.source_currency!=draft.transaction.effective_total().currency());
    std::optional<ReviewRestore> loaded_restore;
    if(undoing && !known_restore){
        Statement saved(impl_->db,"SELECT prior,result,child FROM review_members WHERE answer=? AND batch=? AND ordinal=?");saved.text(1,answer);saved.text(2,id.batch);saved.integer(3,integer(id.ordinal));if(!saved.row())fail(SQLITE_CORRUPT);
        loaded_restore=ReviewRestore{saved.integer(0),saved.integer(1),saved.bytes(2)};known_restore=&*loaded_restore;
    }
    if(committed){
        const auto& current=*current_entry;prior=current.current.revision;if(prior==INT64_MAX)fail(SQLITE_FULL,"Revision capacity exhausted");result=prior+1;
        if(undoing){const auto expected=known_restore->result==current.current.revision?current.current:entry_snapshot(id,known_restore->result,&source);if(!review_restores_revision(impl_->db,id,true,current.current.revision,known_restore->result) || expected.active!=current.current.active || !same_draft(expected.draft,current.current.draft))fail(SQLITE_CONSTRAINT,"Later transaction changes prevent Review Undo");}
        auto after=current.current;after.revision=result;after.active=active;after.draft=draft;
        const auto before=running_balance?*running_balance:unchanged_balance?*unchanged_balance:committed_balance();const Money zero(0,before.currency());
        const auto delta=(active?draft.transaction.effective_total():zero)-(current.current.active?current.current.draft.transaction.effective_total():zero);
        if(unchanged_balance && delta.units()!=0)fail(SQLITE_CONSTRAINT,"Rule application cannot change the account balance");
        std::optional<std::int64_t> ruleset;
#ifdef ISPENTIT_RULES_STORAGE
        std::int64_t rule_revision=prior;
        if(undoing)rule_revision=known_restore->prior;
        Statement mark(impl_->db,"SELECT ruleset_revision FROM entry_rule_fields WHERE batch=? AND ordinal=? AND revision=?");mark.text(1,id.batch);mark.integer(2,integer(id.ordinal));mark.integer(3,rule_revision);if(mark.row())ruleset=mark.integer(0);
#endif
        if(applied_ruleset)ruleset=applied_ruleset;
        store_entry(impl_->db,id,after,ruleset);
        std::string undo_of;
        if(undoing)undo_of=known_restore->child;
        append_financial(impl_->db,child,undoing?app::ChangeKind::undo:active?app::ChangeKind::correct:app::ChangeKind::remove,id,prior,result,before,delta,before+delta,undo_of,financial_sequence(impl_->db),catalog_sequence(impl_->db));
        if(running_balance)*running_balance=before+delta;
        for(const auto& dependency:current.token.dependencies){Statement d(impl_->db,"INSERT INTO change_dependencies VALUES(?,?,?,?)");d.text(1,child);d.text(2,dependency.batch);d.integer(3,dependency.revision);d.integer(4,static_cast<int>(dependency.state));d.done();}
    }else{
        Statement v(impl_->db,"SELECT max(revision) FROM versions WHERE batch=? AND ordinal=?");v.text(1,id.batch);v.integer(2,integer(id.ordinal));if(!v.row() || v.null(0))fail(SQLITE_CORRUPT);prior=v.integer(0);
        if(undoing && !review_restores_revision(impl_->db,id,false,prior,known_restore->result))fail(SQLITE_CONSTRAINT,"Later transaction changes prevent Undo");
        const auto info=batch(impl_->db,id.batch);if(info.revision==INT64_MAX)fail(SQLITE_FULL);result=info.revision+1;
        const auto old=load_row(id,false);const auto kind=fresh_review && old.draft && same_draft(*old.draft,draft)?"decide":"save";
        std::optional<std::int64_t> ruleset;
#ifdef ISPENTIT_RULES_STORAGE
        if(undoing){Statement original(impl_->db,"SELECT f.ruleset_revision FROM review_members m JOIN draft_rule_fields f ON f.batch=m.batch AND f.ordinal=m.ordinal AND f.revision=m.prior WHERE m.answer=? AND m.batch=? AND m.ordinal=?");original.text(1,answer);original.text(2,id.batch);original.integer(3,integer(id.ordinal));if(original.row())ruleset=original.integer(0);}
#endif
        if(applied_ruleset)ruleset=applied_ruleset;
        version(impl_->db,id,result,draft,decision,fresh_review,ruleset);advance(impl_->db,id.batch,info.revision,kind,static_cast<int>(info.state));
    }
    if(undoing){Statement member(impl_->db,"INSERT INTO review_undo_members SELECT id,?1,?2,?4,?5 FROM review_undos WHERE answer=?3");member.text(1,child);member.text(2,known_restore->child);member.text(3,answer);member.integer(4,prior);member.integer(5,result);member.done();}
    if(!undoing){Statement member(impl_->db,"INSERT INTO review_members VALUES(?,?,?,?,?,?,?)");member.text(1,answer);member.text(2,id.batch);member.integer(3,integer(id.ordinal));member.integer(4,committed?1:0);member.integer(5,prior);member.integer(6,result);member.text(7,child);member.done();}
}
// Keep original and current dates aligned for the new adjacent-day opt-in.
// Same-day behavior remains unchanged; edits must not manufacture date tolerance.
static bool automatic_duplicate_dates(const app::ReviewTransaction& a,const app::ReviewTransaction& b,
                                      const qif::Record& x,const qif::Record& y) {
    if(x.date.empty() || y.date.empty() || !x.original_amount || !y.original_amount || *x.original_amount!=*y.original_amount)return false;
    if(x.date==y.date)return a.draft.date==b.draft.date;
    return a.draft.date==x.date && b.draft.date==y.date && imports::adjacent_day_basis(x,y).has_value();
}

static std::optional<imports::Occurrence> automatic_merge_survivor(
    const app::ReviewTransaction& a,const app::ReviewTransaction& b,
    const qif::Record& x,const qif::Record& y,const std::vector<app::TransferView>& relationships) {
    if(a.account!=b.account || a.draft.transaction.effective_total()!=b.draft.transaction.effective_total() ||
       !automatic_duplicate_dates(a,b,x,y))return {};
    const auto protected_row=[](const auto& row){return row.committed || row.note=="Manually entered";};
    if(a.transfer_linked || b.transfer_linked){
        const auto& kept=a.transfer_linked?a:b;
        const auto& incoming=a.transfer_linked?b:a;
        const auto& original=a.transfer_linked?y:x;
        if(!kept.committed || incoming.transfer_linked || protected_row(incoming) || original.format=="manual" ||
           x.payee.empty() || x.payee!=y.payee || (x.date==y.date && !imports::candidate_basis(x,y)))return {};
        const auto endpoint=[&](const auto& side){
            return side.state==transfers::State::committed && side.endpoint.entry==kept.identity;
        };
        const auto linked=std::any_of(relationships.begin(),relationships.end(),[&](const auto& value){
            const auto& link=value.link;
            return !link.unresolved && !link.destination_released && link.origin.state!=transfers::State::removed &&
                link.destination.state!=transfers::State::removed && (endpoint(link.origin) || endpoint(link.destination));
        });
        if(linked)return kept.identity;
        return {};
    }
    if(protected_row(a) && protected_row(b))return {};
    if(protected_row(a))return a.identity;
    if(protected_row(b))return b.identity;
    if(a.import_order>0 && b.import_order>0 && a.import_order!=b.import_order)return a.import_order<b.import_order?a.identity:b.identity;
    return {};
}

// Select stable allocation identities, never a transaction-total approximation.
// Occupied allocations are excluded exactly as in Review discovery; disposable
// generated counterparts remain eligible for the existing replacement command.
std::optional<std::pair<std::string,std::string>> ImportStore::automatic_link_allocations(
    const app::ReviewTransaction& left,const app::ReviewTransaction& right,const std::vector<app::TransferView>& relationships,bool unique) const {
    if(left.account==right.account || review_opening_balance(left.draft) || review_opening_balance(right.draft) || imports::posting_distance(left.draft.date,right.draft.date)>7)return {};
    std::set<std::pair<imports::Occurrence,std::string>> occupied;
    for(const auto& v:relationships)if(!v.link.unresolved && !v.link.destination_released && v.link.origin.state!=transfers::State::removed && v.link.destination.state!=transfers::State::removed){
        if((v.link.origin.independent_evidence || v.link.origin.ledger_entry) && !v.link.destination.independent_evidence && !v.link.destination.ledger_entry && !v.link.destination.attached_evidence && !v.link.destination.proposed_evidence)continue;
        for(const auto* side:{&v.link.origin,&v.link.destination}){
            occupied.insert({side->endpoint.entry,side->endpoint.allocation});
            if(side->attached_evidence)occupied.insert({side->attached_evidence->endpoint.entry,side->attached_evidence->endpoint.allocation});
            if(side->proposed_evidence)occupied.insert({side->proposed_evidence->endpoint.entry,side->proposed_evidence->endpoint.allocation});
        }
    }
    std::optional<std::pair<std::string,std::string>> match;
    for(const auto& a:left.draft.transaction.allocations())for(const auto& b:right.draft.transaction.allocations()){
        if(occupied.contains({left.identity,a.identity}) || occupied.contains({right.identity,b.identity}) || !review_link_category(a.category,right.account) || !review_link_category(b.category,left.account))continue;
        if(!unique){
            // A remaining manual-choice candidate is still a competitor, even
            // when an explicit destination permits an amount difference.
            const auto& outgoing=a.amount.units()<0?a:b;const auto target=a.amount.units()<0?right.account:left.account;
            const auto name=transfer_name(outgoing.category);
            if(imports::link_amount_candidate(a.amount,b.amount,name && resolve_account_name(*name)==target))return std::pair{a.identity,b.identity};
            continue;
        }
        if(a.amount.currency()!=b.amount.currency() || a.amount.units()==INT64_MIN || b.amount.units()==INT64_MIN || a.amount.units()==0 || a.amount.units()!=-b.amount.units())continue;
        if(match)return {}; // A second exact allocation pair requires a choice.
        match=std::pair{a.identity,b.identity};
    }
    return match;
}

// Build once, reserve same-day pairs, then inspect the remaining graph once.
// No per-pair Review rebuild or repeated elimination of ambiguous groups.
std::vector<app::ReviewAnswer> ImportStore::automatic_review_plan(const std::vector<std::string>& batches,bool merges,bool links) const {
    if((!merges && !links) || batches.empty() || ActionChain(impl_->db).preparing())return {};
    return automatic_review_plan(review_sheet(),batches,merges,links,{});
}
std::vector<app::ReviewAnswer> ImportStore::automatic_review_plan(const app::ReviewSheet& sheet,const std::vector<std::string>& batches,bool merges,bool links,const std::set<imports::Occurrence>& excluded) const {
    const auto relationships=all_transfers();
    using Id=imports::Occurrence;
    struct Edge {Id left,right;app::ReviewKind kind;std::string question;int distance;};
    std::map<Id,app::ReviewTransaction> rows;
    std::map<Id,qif::Record> originals;
    std::vector<Edge> edges;
    std::set<Id> blocked=excluded;
    const auto reopened=links?reopened_link_participants():std::set<Id>{};
    for(const auto& q:sheet.questions)for(const auto& r:q.rows)rows.emplace(r.identity,r);
    const auto previous=impl_->selected_account;
    struct Restore {std::int64_t& target;std::int64_t value;~Restore(){target=value;}} restore{impl_->selected_account,previous};
    auto original=[&](const Id& id)->const qif::Record& {
        if(!originals.contains(id)){impl_->selected_account=rows.at(id).account;originals.emplace(id,load_row(id,false).source);}
        return originals.at(id);
    };
    std::set<std::pair<Id,Id>> seen;
    auto add=[&](const Id& a,const Id& b,const app::ReviewQuestion& q){
        if(!rows.contains(a) || !rows.contains(b) || a==b)return;
        const auto pair=a<b?std::pair{a,b}:std::pair{b,a};
        if(!seen.insert(pair).second)return;
        int distance=0;
        if(q.kind==app::ReviewKind::same){
            const auto& x=original(a);const auto& y=original(b);
            if(x.date.empty() || y.date.empty()){blocked.insert(a);blocked.insert(b);return;}
            distance=imports::posting_distance(x.date,y.date);
        }else distance=imports::posting_distance(rows.at(a).draft.date,rows.at(b).draft.date);
        edges.push_back({a,b,q.kind,q.key,distance});
    };
    for(const auto& q:sheet.questions){
        if(q.kind==app::ReviewKind::correction){for(const auto& r:q.rows)blocked.insert(r.identity);if(q.ordinal)blocked.insert({q.batch,*q.ordinal});continue;}
        if(q.kind==app::ReviewKind::same){
            for(const auto& r:q.rows)for(const auto& other:r.duplicate_candidates)add(r.identity,other,q);
        }else if(q.kind==app::ReviewKind::link && !q.rows.empty()){
            for(std::size_t i=1;i<q.rows.size();++i)add(q.rows.front().identity,q.rows[i].identity,q);
        }
    }
    std::stable_sort(edges.begin(),edges.end(),[](const auto& a,const auto& b){return a.distance<b.distance;});
    std::set<Id> joined;
    Statement prior(impl_->db,"SELECT batch,ordinal,target_batch,target_ordinal FROM review_merges");
    while(prior.row()){joined.insert({prior.bytes(0),static_cast<std::size_t>(prior.integer(1))});joined.insert({prior.bytes(2),static_cast<std::size_t>(prior.integer(3))});}
    std::vector<app::ReviewAnswer> result;
    std::set<Id> used;
    for(int pass=0;pass<2;++pass){
        std::map<Id,std::set<Id>> peers;
        for(const auto& edge:edges){
            if(used.contains(edge.left) || used.contains(edge.right) || (pass==0 && edge.distance!=0))continue;
            peers[edge.left].insert(edge.right);peers[edge.right].insert(edge.left);
        }
        for(const auto& edge:edges){
            if((pass==0 && edge.distance!=0) || (edge.kind==app::ReviewKind::same?!merges:!links))continue;
            if(edge.kind==app::ReviewKind::link && (reopened.contains(edge.left) || reopened.contains(edge.right)))continue;
            const auto& a=rows.at(edge.left);const auto& b=rows.at(edge.right);
            if(std::find(batches.begin(),batches.end(),a.identity.batch)==batches.end() && std::find(batches.begin(),batches.end(),b.identity.batch)==batches.end())continue;
            if(blocked.contains(a.identity) || blocked.contains(b.identity) || peers[a.identity].size()!=1 || peers[b.identity].size()!=1 || used.contains(a.identity) || used.contains(b.identity))continue;
            // A second keep-one join would make selective Unmerge unavailable.
            if(joined.contains(a.identity) || joined.contains(b.identity))continue;
            app::ReviewAnswer answer;answer.automatic=true;answer.generation=sheet.generation;answer.question=edge.question;answer.selected={a.identity,b.identity};
            if(edge.kind==app::ReviewKind::same){
                const auto& x=originals.at(a.identity);const auto& y=originals.at(b.identity);
                answer.survivor=automatic_merge_survivor(a,b,x,y,relationships);
                if(!answer.survivor)continue;
                if(a.transfer_linked || b.transfer_linked){
                    const auto& incoming=a.transfer_linked?b:a;
                    if(std::find(batches.begin(),batches.end(),incoming.identity.batch)==batches.end())continue;
                }
                answer.action=app::ReviewAction::merge;
            }else{
                const auto allocations=automatic_link_allocations(a,b,relationships);
                if(!allocations)continue;
                answer.left_allocation=allocations->first;answer.right_allocation=allocations->second;
                answer.action=app::ReviewAction::link;
            }
            result.push_back(std::move(answer));used.insert(a.identity);used.insert(b.identity);
        }
    }
    return result;
}

std::set<imports::Occurrence> ImportStore::reopened_link_participants() const {
    std::set<imports::Occurrence> rows;
    Statement reopened(impl_->db,R"SQL(
SELECT c.batch,c.ordinal FROM review_choices c JOIN review_answers a ON a.id=c.answer
WHERE a.question='import-reopen-link' AND NOT EXISTS(SELECT 1 FROM review_undos u WHERE u.answer=a.id)
AND a.sequence>(SELECT coalesce(max(r.sequence),0) FROM review_answers r JOIN acceptance_states s ON s.id=r.id WHERE s.undo_id IS NULL)
)SQL");
    while(reopened.row())rows.insert({reopened.bytes(0),static_cast<std::size_t>(reopened.integer(1))});
    return rows;
}

std::vector<ImportStore::ImportLinkReopen> ImportStore::import_links_to_reopen(
    const std::vector<std::string>& batches,const app::OperationContext& context) const {
    const auto pending=pending_review_links();
    if(pending.empty())return {};
    const std::set<std::string> imported(batches.begin(),batches.end());
    struct ImportDates {std::int64_t account; std::string first,last;};
    std::vector<ImportDates> dates;
    for(const auto& batch:batches){
        Statement range(impl_->db,R"SQL(
SELECT b.account_id,min(v.date),max(v.date) FROM batches b JOIN versions v ON v.batch=b.id
WHERE b.id=? AND v.decision=1 AND v.revision=(SELECT max(p.revision) FROM versions p WHERE (p.batch,p.ordinal)=(v.batch,v.ordinal))
GROUP BY b.account_id
)SQL");
        range.text(1,batch);
        if(range.row())dates.push_back({range.integer(0),range.bytes(1),range.bytes(2)});
    }
    const auto nearby=[&](const transfers::Side& side){
        return std::any_of(dates.begin(),dates.end(),[&](const auto& range){
            return side.endpoint.account!=range.account &&
                   ((range.first<=side.date && side.date<=range.last) ||
                    imports::posting_distance(side.date,range.first)<=7 || imports::posting_distance(side.date,range.last)<=7);
        });
    };
    auto projected=all_transfers();
    struct ProvisionalLink {
        transfers::Endpoint origin,destination;
        ImportLinkReopen reopen;
    };
    std::vector<ProvisionalLink> candidates;
    std::map<std::string,std::size_t> positions;
    for(std::size_t i=0;i<projected.size();++i)positions.emplace(projected[i].link.identity,i);
    std::set<std::string> projected_ids;
    for(const auto& identity:pending){
        context.checkpoint();
        const auto& link=projected.at(positions.at(identity)).link;
        const auto& left=link.origin.endpoint.entry;
        const auto& right=link.destination.endpoint.entry;
        if(link.origin.state!=transfers::State::draft || link.destination.state!=transfers::State::draft ||
           imported.contains(left.batch) || imported.contains(right.batch) ||
           (!nearby(link.origin) && !nearby(link.destination)))continue;
        auto plan=link_unmerge_plan({left},identity);
        if(!plan || plan->source_answer.empty())continue;
        Statement automatic(impl_->db,"SELECT 1 FROM review_answers WHERE id=? AND question LIKE 'link:%' AND substr(request,-5)='|auto'");
        automatic.text(1,plan->source_answer);
        if(!automatic.row())continue;
        const auto committed=[](const auto& view){
            return view.link.origin.state==transfers::State::committed || view.link.destination.state==transfers::State::committed;
        };
        if(std::any_of(plan->steps.begin(),plan->steps.end(),[&](const auto& step){
            return projected_ids.contains(step.current.link.identity) || committed(step.current) || committed(step.next);
        }))continue;
        candidates.push_back({link.origin.endpoint,link.destination.endpoint,{std::move(*plan),{left,right}}});
        for(const auto& step:candidates.back().reopen.unmerge.steps){
            projected_ids.insert(step.next.link.identity);
            projected.at(positions.at(step.next.link.identity))=step.next;
        }
    }
    if(candidates.empty())return {};

    // The ordinary Review predicates still apply when the provisional allocation
    // is made available. Only a candidate for that allocation can reopen a link.
    const auto sheet=build_review_sheet(link_exclusions(),{},&projected);
    std::map<imports::Occurrence,std::vector<const app::ReviewTransaction*>> peers;
    std::map<imports::Occurrence,const app::ReviewTransaction*> rows;
    for(const auto& question:sheet.questions)if(question.kind==app::ReviewKind::link && question.rows.size()>1){
        const auto& first=question.rows.front();
        rows.try_emplace(first.identity,&first);
        for(auto other=question.rows.begin()+1;other!=question.rows.end();++other){
            rows.try_emplace(other->identity,&*other);
            peers[first.identity].push_back(&*other);
            peers[other->identity].push_back(&first);
        }
    }
    const auto eligible=[&](const transfers::Endpoint& endpoint,const app::ReviewTransaction& other){
        const auto& row=*rows.at(endpoint.entry);
        const auto& parts=row.draft.transaction.allocations();
        const auto part=std::find_if(parts.begin(),parts.end(),[&](const auto& p){return p.identity==endpoint.allocation;});
        if(part==parts.end() || occupied_parts(impl_->link_occupied,endpoint.entry).contains(endpoint.allocation) ||
           !review_link_category(part->category,other.account))return false;
        return std::any_of(other.draft.transaction.allocations().begin(),other.draft.transaction.allocations().end(),[&](const auto& p){
            if(occupied_parts(impl_->link_occupied,other.identity).contains(p.identity) || !review_link_category(p.category,row.account))return false;
            const auto name=transfer_name(part->amount.units()<0?part->category:p.category);
            const auto account=part->amount.units()<0?other.account:row.account;
            return imports::link_amount_candidate(part->amount,p.amount,name && resolve_account_name(*name)==account);
        });
    };
    std::vector<ImportLinkReopen> reopened;
    for(auto& candidate:candidates){
        context.checkpoint();
        bool new_match=false;
        for(const auto* endpoint:{&candidate.origin,&candidate.destination})for(const auto* other:peers[endpoint->entry]){
            if(!imported.contains(other->identity.batch) || !eligible(*endpoint,*other))continue;
            candidate.reopen.participants.insert(other->identity);
            new_match=true;
        }
        if(new_match)reopened.push_back(std::move(candidate.reopen));
    }
    return reopened;
}

app::ReviewReceipt ImportStore::answer_automatic_review(std::string_view operation,const app::ReviewAnswer& answer) {
    return write_automatic_review(operation,answer,{});
}
app::ReviewReceipt ImportStore::write_automatic_review(std::string_view operation,const app::ReviewAnswer& answer,std::string_view parent) {
    if(answer.question==app::rejected_transfer_merge_question)
        fail(SQLITE_CONSTRAINT,"Select the two rows in the ledger to merge this payment.");
    // A saved retry must match its original request. It does not rebuild Review.
    // The import batch is already inside its transaction, so this lookup is not
    // an outcome check across a commit boundary.
    if(parent.empty() && !impl_->enclosing_automatic_review && review_outcome(operation)){
        struct Guard {bool& flag;~Guard(){flag=false;}} guard{impl_->automatic_review};impl_->automatic_review=true;
        return answer_review(operation,answer);
    }
    // The import already fixed the plan. Revalidate these two rows only. An
    // earlier pair does not make a new automatic pair, and rebuilding Review
    // for every pair rereads the whole file.
    const auto refuse=[]{fail(SQLITE_CONSTRAINT,"This match needs review. No automatic change was saved.");};
    if(!answer.automatic || answer.selected.size()!=2 || (parent.empty() && answer.generation!=review_generation(impl_->db)) || (answer.action!=app::ReviewAction::merge && answer.action!=app::ReviewAction::link))refuse();
    auto joined=[&](const imports::Occurrence& id){Statement prior(impl_->db,"SELECT 1 FROM review_merges WHERE (batch=?1 AND ordinal=?2) OR (target_batch=?1 AND target_ordinal=?2)");prior.text(1,id.batch);prior.integer(2,integer(id.ordinal));return prior.row();};
    if(joined(answer.selected[0]) || joined(answer.selected[1]))refuse();
    const auto previous=impl_->selected_account;
    struct Restore {std::int64_t& target;std::int64_t value;~Restore(){target=value;}} restore{impl_->selected_account,previous};
    auto describe=[&](const imports::Occurrence& id){
        const auto owner=account_for_batch(id.batch);impl_->selected_account=owner.identity;const auto loaded=load_row(id,false);
        if(!loaded.draft || loaded.excluded_by_clear || loaded.matched_generated || loaded.review_stale || loaded.decision.disposition==imports::Disposition::duplicate)refuse();
        app::ReviewTransaction row{id,owner.identity,owner.name,*loaded.draft,transaction_accepted(id),batch(impl_->db,id.batch).manual?"Manually entered":""};
        row.transfer_linked=transfer_linked(id);
        Statement order(impl_->db,"SELECT min(sequence) FROM records WHERE batch=?");order.text(1,id.batch);if(order.row() && !order.null(0))row.import_order=order.integer(0);
        return std::pair{std::move(row),loaded.source};
    };
    const auto left=describe(answer.selected[0]);const auto right=describe(answer.selected[1]);
    const bool merge=answer.action==app::ReviewAction::merge;
    if(merge){
        const auto& a=left.first;const auto& b=right.first;
        const auto relationships=a.transfer_linked || b.transfer_linked?all_transfers():std::vector<app::TransferView>{};
        const auto survivor=automatic_merge_survivor(a,b,left.second,right.second,relationships);
        if(!survivor || answer.survivor!=survivor)refuse();
    }else{
        const auto allocations=automatic_link_allocations(left.first,right.first,all_transfers());
        if(!allocations || answer.split_difference || !answer.remainder_category.empty())refuse();
        // Existing single-allocation requests may omit identities. Splits must
        // name the exact pair chosen by the plan; never silently pick another.
        const auto matches=[](const app::ReviewTransaction& row,const std::string& requested,const std::string& expected){return requested==expected || (requested.empty() && row.draft.transaction.allocations().size()==1);};
        if(!matches(left.first,answer.left_allocation,allocations->first) || !matches(right.first,answer.right_allocation,allocations->second))refuse();
    }
    app::ReviewSheet sheet;sheet.generation=answer.generation;
    app::ReviewQuestion question{answer.question,merge?app::ReviewKind::same:app::ReviewKind::link,left.first.account,left.first.account_name,merge?"Are these the same?":"Does this link with any of these?",left.first.identity.batch,left.first.identity.ordinal,{left.first,right.first}};
    sheet.questions.push_back(std::move(question));
    struct Guard {bool& flag;~Guard(){flag=false;}} guard{impl_->automatic_review};impl_->automatic_review=true;
    return write_review_answer(operation,answer,sheet,parent);
}
void ImportStore::save_automatic_import_review(std::string_view operation,const std::vector<app::ReviewAnswer>& plan,const app::OperationContext& context) {
    identifier(operation);if(operation.size()>64)fail(SQLITE_MISUSE,"Automatic import review identity is too long");
    if(plan.empty() || !sqlite3_get_autocommit(impl_->db))fail(SQLITE_MISUSE,"Automatic import review requires its own transaction");
    Atomic transaction(impl_->db);
    write_automatic_import_review(operation,plan,context);
    context.checkpoint("Saving the import matches");
    finish([&]{transaction.commit();},true);
    impl_->redo.clear();impl_->redo_names.clear();
}

app::AutomaticImportReview ImportStore::write_automatic_import_review(std::string_view operation,const std::vector<app::ReviewAnswer>& plan,const app::OperationContext& context) {
    std::size_t mergeTotal=0,linkTotal=0;
    for(const auto& planned:plan){if(planned.action==app::ReviewAction::merge)++mergeTotal;else if(planned.action==app::ReviewAction::link)++linkTotal;else fail(SQLITE_CONSTRAINT,"Automatic import review accepts only Merge and Link");}
    struct Enclosed {bool& flag;~Enclosed(){flag=false;}} enclosed{impl_->enclosing_automatic_review};impl_->enclosing_automatic_review=true;
    std::size_t mergeIndex=0,linkIndex=0,serial=0;
    for(const auto& planned:plan){
        const bool merging=planned.action==app::ReviewAction::merge;
        if(merging)++mergeIndex;else ++linkIndex;
        context.checkpoint(merging
            ?"Merging duplicate suggestions, "+std::to_string(mergeIndex)+" of "+std::to_string(mergeTotal)
            :"Linking transfer suggestions, "+std::to_string(linkIndex)+" of "+std::to_string(linkTotal));
        auto answer=planned;answer.generation=review_generation(impl_->db);
        answer_automatic_review(std::string(operation)+"-"+std::to_string(++serial),answer);
    }
    return {mergeTotal,linkTotal,0};
}

app::AutomaticImportReview ImportStore::review_completed_import(std::string_view operation,const std::vector<std::string>& batches,
                                                               bool merges,bool links,const app::OperationContext& context) {
    if(batches.empty())return {};
    identifier(operation);if(operation.size()>64)fail(SQLITE_MISUSE,"Automatic import review identity is too long");
    if(!sqlite3_get_autocommit(impl_->db))fail(SQLITE_MISUSE,"Automatic import review requires its own transaction");
    transfer_codec::Writer request;
    request.number(merges);request.number(links);
    for(const auto& batch:batches)request.text(batch);
    const auto outcome=[&]() -> std::optional<app::AutomaticImportReview> {
        Statement saved(impl_->db,"SELECT question,request FROM review_answers WHERE id=?");
        saved.text(1,operation);
        if(!saved.row())return {};
        if(saved.bytes(0)!="import-automatic-review")fail(SQLITE_CONSTRAINT,"Operation identity belongs to another Review command");
        const auto payload=saved.bytes(1);
        transfer_codec::Reader receipt{payload};
        const auto merged=receipt.number(),linked=receipt.number(),reopened=receipt.number();
        if(merged<0 || linked<0 || reopened<0)fail(SQLITE_CORRUPT,"Invalid automatic Review receipt");
        if(receipt.bytes!=request.bytes)fail(SQLITE_CONSTRAINT,"Automatic Review retry changed its import or settings.");
        return app::AutomaticImportReview{static_cast<std::size_t>(merged),static_cast<std::size_t>(linked),static_cast<std::size_t>(reopened)};
    };
    if(const auto saved=outcome())return *saved;
    if(ActionChain(impl_->db).preparing())return {};
    const auto reopen=import_links_to_reopen(batches,context);
    auto plan=reopen.empty()?automatic_review_plan(batches,merges,links):std::vector<app::ReviewAnswer>{};
    if(reopen.empty() && plan.empty())return {};
    std::string source;
    if(!reopen.empty())for(const auto& batch:batches){
        Statement owner(impl_->db,"SELECT source_id FROM batches WHERE id=?");
        owner.text(1,batch);
        if(!owner.row() || (!source.empty() && source!=owner.bytes(0)))
            fail(SQLITE_CONSTRAINT,"Review requires batches from the same import.");
        source=owner.bytes(0);
    }
    struct Selection {std::int64_t& account;std::int64_t prior;~Selection(){account=prior;}} selection{impl_->selected_account,impl_->selected_account};
    app::AutomaticImportReview result;
    bool committing=false;
    try {
        Atomic transaction(impl_->db);
        std::size_t index=0;
        for(const auto& item:reopen){
            context.checkpoint("Reopening transfer suggestions");
            const auto child=std::string(operation)+"-reopen-"+std::to_string(++index);
            write_unmerge_links(child,item.unmerge,source);
            for(const auto& row:item.participants){
                Statement choice(impl_->db,"INSERT INTO review_choices VALUES(?,1,?,?,0)");
                choice.text(1,child);choice.text(2,row.batch);choice.integer(3,integer(row.ordinal));choice.done();
            }
        }
        if(!reopen.empty() && (merges || links))plan=automatic_review_plan(batches,merges,links);
        if(!plan.empty())result=write_automatic_import_review(operation,plan,context);
        result.reopened=reopen.size();
        transfer_codec::Writer receipt;
        receipt.number(integer(result.merged));receipt.number(integer(result.linked));receipt.number(integer(result.reopened));
        Statement saved(impl_->db,"INSERT INTO review_answers VALUES(?,(SELECT coalesce(max(sequence),0)+1 FROM review_answers),0,'import-automatic-review',?,?)");
        saved.text(1,operation);saved.text(2,receipt.bytes+request.bytes);saved.integer(3,review_generation(impl_->db));saved.done();
        context.checkpoint("Saving the import matches");
        finish([&]{context.seal();committing=true;transaction.commit();},true);
    }catch(...){
        if(!committing)throw;
        bool saved=false;
        try {
            if(!sqlite3_get_autocommit(impl_->db))throw app::OperationOutcomeUnknown();
            saved=outcome().has_value();
        }catch(...){throw app::OperationOutcomeUnknown();}
        if(!saved)throw;
    }
    impl_->redo.clear();impl_->redo_names.clear();
    return result;
}

app::ReviewReceipt ImportStore::answer_review(std::string_view operation,const app::ReviewAnswer& answer) {
    diag::Span span(diag::Code::review_write);
    identifier(operation);if(operation.size()>80)fail(SQLITE_MISUSE);const auto encoded=review_request(answer);
    if(const auto prior=review_outcome(operation)){Statement s(impl_->db,"SELECT request FROM review_answers WHERE id=?");s.text(1,operation);if(!s.row() || s.bytes(0)!=encoded)fail(SQLITE_CONSTRAINT,"Review retry changed its answer");return *prior;}
    const auto generation=review_generation(impl_->db);
    if(generation==INT64_MAX)fail(SQLITE_FULL,"Revision capacity exhausted");
    if(generation!=answer.generation)fail(SQLITE_CONSTRAINT,"The transactions changed. Review them again.");
    if(answer.question==app::rejected_transfer_merge_question){
        if(answer.action!=app::ReviewAction::link || answer.automatic || answer.split_difference ||
           answer.survivor || !answer.remainder_category.empty() || answer.selected.size()!=2)
            fail(SQLITE_CONSTRAINT,"Select the two rows for this payment again.");
        const auto sheet=rejected_transfer_merge({answer.selected.begin(),answer.selected.end()});
        if(sheet.questions.empty())fail(SQLITE_CONSTRAINT,"These rows no longer match. Select the bank transaction and its extra entry again.");
        const auto& rows=sheet.questions.front().rows;
        if(answer.selected.front()!=rows.front().identity || answer.left_allocation!=rows.back().suggested_left_allocation ||
           answer.right_allocation!=rows.back().suggested_right_allocation)
            fail(SQLITE_CONSTRAINT,"These rows no longer match. Select the bank transaction and its extra entry again.");
        return write_review_answer(operation,answer,sheet);
    }
    auto sheet=review_sheet();
    if(answer.question=="selected" && answer.action==app::ReviewAction::merge){
        const auto owner=account();app::ReviewQuestion manual{"selected",app::ReviewKind::same,owner.identity,owner.name,"Are these the same?","",{}, {}};
        const std::set<imports::Occurrence> wanted(answer.selected.begin(),answer.selected.end());
        for(const auto& row:current_ledger())if(wanted.contains(row.identity) && !row.identity.batch.starts_with("~transfer-"))manual.rows.push_back({row.identity,owner.identity,owner.name,row.draft,row.committed,batch(impl_->db,row.identity.batch).manual?"Manually entered":""});
        sheet.questions.push_back(std::move(manual));
    }
    return write_review_answer(operation,answer,sheet);
}
app::ReviewReceipt ImportStore::write_review_answer(std::string_view operation,const app::ReviewAnswer& answer,const app::ReviewSheet& sheet,std::string_view parent) {
    if(!parent.empty() && (sqlite3_get_autocommit(impl_->db) || answer.action==app::ReviewAction::separate))fail(SQLITE_MISUSE,"A batch child requires its enclosing Review transaction");
    if(impl_->enclosing_automatic_review && (parent.empty()==false || sqlite3_get_autocommit(impl_->db)))fail(SQLITE_MISUSE,"Automatic import review requires its enclosing transaction");
    const auto cache_changes=sqlite3_total_changes64(impl_->db);
    const auto encoded=review_request(answer);
    if(answer.action==app::ReviewAction::accept_missing){
        const auto question=std::find_if(sheet.questions.begin(),sheet.questions.end(),[&](const auto& q){return q.key==answer.question && q.waiting_account!=0;});
        if(question==sheet.questions.end() || !answer.selected.empty())fail(SQLITE_CONSTRAINT,"This waiting transfer has changed");
        const auto values=all_transfers();const auto old=std::find_if(values.begin(),values.end(),[&](const auto& v){return v.link.identity==question->waiting_link;});if(old==values.end())fail(SQLITE_CONSTRAINT);
        const auto& destination=old->link.destination;
        if(old->link.destination_released || old->link.origin.endpoint.entry!=question->rows.front().identity ||
           destination.ledger_entry || destination.attached_evidence || destination.accepted_unmatched || destination.endpoint.account!=question->waiting_account)
            fail(SQLITE_CONSTRAINT,"This waiting transfer has changed");
        struct Guard {Impl& state;std::int64_t selected;~Guard(){state.selected_account=selected;state.composing_review=false;}} guard{*impl_,impl_->selected_account};
        std::optional<Atomic> transaction;
        if(parent.empty())transaction.emplace(impl_->db);
        Statement receipt(impl_->db,"INSERT INTO review_answers VALUES(?,(SELECT coalesce(max(sequence),0)+1 FROM review_answers),?,?,?,?)");receipt.text(1,operation);receipt.integer(2,4);receipt.text(3,parent.empty()?answer.question:"batch-child:"+std::string(parent));receipt.text(4,encoded);receipt.integer(5,answer.generation);receipt.done();
        impl_->selected_account=old->link.destination.endpoint.account;impl_->composing_review=true;
        app::TransferRequest request{};request.action=app::TransferAction::accept;request.link=old->link.identity;request.expected_sequence=transfer_sequence();
        const auto child=std::string(operation)+"-accept";apply_transfer(child,request);impl_->composing_review=false;
        const auto updated=all_transfers();const auto next=std::find_if(updated.begin(),updated.end(),[&](const auto& v){return v.link.identity==request.link;});
        if(next==updated.end())fail(SQLITE_CORRUPT,"Saved transfer is missing");
        Statement history(impl_->db,"INSERT INTO review_link_history VALUES(?,?,?,?,?,?)");history.text(1,operation);history.text(2,request.link);history.blob(3,transfer_codec::encode(*old));history.blob(4,transfer_codec::encode(*next));history.text(5,child);history.integer(6,old->sequence);history.done();
        if(transaction){
            Statement stack(impl_->db,"INSERT INTO review_stack VALUES(?,?)");stack.text(1,operation);stack.integer(2,answer.generation+1);stack.done();impl_->pending_review_action=operation;
            finish([&]{transaction->commit();});
        }
        return {std::string(operation)};
    }
    const auto question=std::find_if(sheet.questions.begin(),sheet.questions.end(),[&](const auto& q){return q.key==answer.question;});if(question==sheet.questions.end())fail(SQLITE_CONSTRAINT,"This question has already changed");
    if(question->kind!=app::ReviewKind::same && question->kind!=app::ReviewKind::link)fail(SQLITE_CONSTRAINT,"Use the action shown for this import problem.");
    const bool same=question->kind==app::ReviewKind::same;
    if(same!=(answer.action==app::ReviewAction::merge || answer.action==app::ReviewAction::separate))fail(SQLITE_CONSTRAINT,"Invalid Review answer");
    std::set<imports::Occurrence> selected(answer.selected.begin(),answer.selected.end());
    if(selected.size()!=answer.selected.size())fail(SQLITE_CONSTRAINT,"Select each transaction only once");
    if((answer.action==app::ReviewAction::separate && selected.empty()) || answer.action==app::ReviewAction::not_linked)for(const auto& row:question->rows)selected.insert(row.identity);
    const bool focused_separate=answer.action==app::ReviewAction::separate && !answer.selected.empty();
    if(focused_separate && answer.selected.size()>2)fail(SQLITE_CONSTRAINT,"Choose a pair or one transaction and all its matches");
    const auto separate_origin=focused_separate?answer.selected.front():imports::Occurrence{};
    if(focused_separate && selected.size()==1){
        const auto origin=std::find_if(question->rows.begin(),question->rows.end(),[&](const auto& r){return r.identity==separate_origin;});
        if(origin==question->rows.end())fail(SQLITE_CONSTRAINT,"Select a transaction in this question");
        selected.insert(origin->duplicate_candidates.begin(),origin->duplicate_candidates.end());
    }
    if(selected.size()<2)fail(SQLITE_CONSTRAINT,"Select at least two transactions");
    std::vector<app::ReviewTransaction> chosen;
    for(const auto& id:selected){const auto row=std::find_if(question->rows.begin(),question->rows.end(),[&](const auto& r){return r.identity==id;});if(row==question->rows.end())fail(SQLITE_CONSTRAINT,"Select transactions in this question");chosen.push_back(*row);}
    std::optional<imports::Occurrence> survivor=answer.action==app::ReviewAction::merge?answer.survivor:std::nullopt;
    if(answer.action==app::ReviewAction::merge){
        const auto committed=std::count_if(chosen.begin(),chosen.end(),[](const auto& r){return r.committed;});
        // Revalidate the survivor using current relationships and import order.
        for(auto& row:chosen){row.transfer_linked=transfer_linked(row.identity);Statement order(impl_->db,"SELECT min(sequence) FROM records WHERE batch=?");order.text(1,row.identity.batch);if(order.row())row.import_order=order.integer(0);}
        const auto linked=std::count_if(chosen.begin(),chosen.end(),[](const auto& r){return r.transfer_linked;});
        const auto manual=std::count_if(chosen.begin(),chosen.end(),[&](const auto& r){return batch(impl_->db,r.identity.batch).manual;});
        const auto protected_count=std::count_if(chosen.begin(),chosen.end(),[](const auto& r){return r.transfer_linked || r.committed || r.note=="Manually entered";});
        if(protected_count==1){
            const auto keep=std::find_if(chosen.begin(),chosen.end(),[](const auto& r){return r.transfer_linked || r.committed || r.note=="Manually entered";})->identity;
            if(survivor && *survivor!=keep)fail(SQLITE_CONSTRAINT,"Keep the established transaction or resolve it separately");
            survivor=keep;
        }
        if(manual && survivor && !batch(impl_->db,survivor->batch).manual)fail(SQLITE_CONSTRAINT,"Keep the manually entered transaction or resolve it separately");
        if(!survivor && !linked && !manual && !committed){
            const auto first=std::min_element(chosen.begin(),chosen.end(),[](const auto& a,const auto& b){return a.import_order<b.import_order;});
            if(first->import_order>0 && std::count_if(chosen.begin(),chosen.end(),[&](const auto& r){return r.import_order==first->import_order;})==1)survivor=first->identity;
        }
        if(!survivor || !selected.contains(*survivor))fail(SQLITE_CONSTRAINT,"Choose the transaction to keep");
        for(const auto& r:chosen){if(r.account!=chosen.front().account)fail(SQLITE_CONSTRAINT,"Merge transactions within the same account");if(r.draft.transaction.effective_total()!=chosen.front().draft.transaction.effective_total())fail(SQLITE_CONSTRAINT,"Amounts differ. Edit the transactions before merging.");if(r.identity!=*survivor && transfer_linked(r.identity))fail(SQLITE_CONSTRAINT,"Resolve the existing links before merging this transaction");}
    }
    struct Scope{Impl& state;std::int64_t selected;bool cleaning;~Scope(){state.selected_account=selected;state.cleaning=cleaning;state.composing_review=false;}} scope{*impl_,impl_->selected_account,impl_->cleaning};
    std::unique_ptr<Atomic> transaction;if(parent.empty() && !impl_->enclosing_automatic_review)transaction=std::make_unique<Atomic>(impl_->db);
    Statement receipt(impl_->db,"INSERT INTO review_answers VALUES(?,(SELECT coalesce(max(sequence),0)+1 FROM review_answers),?,?,?,?)");receipt.text(1,operation);receipt.integer(2,static_cast<int>(answer.action));receipt.text(3,parent.empty()?answer.question:"batch-child:"+std::string(parent));receipt.text(4,encoded);receipt.integer(5,answer.generation);receipt.done();
    const auto choice=[&](int kind,const imports::Occurrence& id,bool resolved){Statement p(impl_->db,"INSERT INTO review_choices VALUES(?,?,?,?,?)");p.text(1,operation);p.integer(2,kind);p.text(3,id.batch);p.integer(4,integer(id.ordinal));p.integer(5,resolved?1:0);p.done();};
    std::size_t child=0;const auto next=[&]{return std::string(operation)+"-"+std::to_string(++child);};
    if(same){
        // Selected rows leave this question. Remaining rows retain their mutual
        // comparisons, including exactly two remaining candidates.
        if(focused_separate){
            const auto& origin=*std::find_if(chosen.begin(),chosen.end(),[&](const auto& r){return r.identity==separate_origin;});
            for(const auto& row:chosen)if(row.identity!=separate_origin && std::find(origin.duplicate_candidates.begin(),origin.duplicate_candidates.end(),row.identity)==origin.duplicate_candidates.end())fail(SQLITE_CONSTRAINT,"This pair is no longer a suggested match");
            for(const auto& row:chosen)choice(0,row.identity,row.identity==separate_origin);
        }else for(const auto& row:question->rows)choice(0,row.identity,selected.contains(row.identity));
        if(survivor)std::stable_sort(chosen.begin(),chosen.end(),[&](const auto& a,const auto& b){return a.identity==*survivor && b.identity!=*survivor;});
        for(const auto& row:chosen){
            impl_->selected_account=row.account;
            // A pair rejection must leave other comparisons and their unresolved
            // import decisions intact. Only resolved endpoints become included.
            if(focused_separate && std::any_of(row.duplicate_candidates.begin(),row.duplicate_candidates.end(),[&](const auto& other){return row.identity==separate_origin?!selected.contains(other):other!=separate_origin;}))continue;
            const bool loser=survivor && row.identity!=*survivor;
            if(loser){Statement mapping(impl_->db,"INSERT INTO review_merges VALUES(?,?,?,?,?)");mapping.text(1,row.identity.batch);mapping.integer(2,integer(row.identity.ordinal));mapping.text(3,survivor->batch);mapping.integer(4,integer(survivor->ordinal));mapping.text(5,operation);mapping.done();}
            // Capture sources before version triggers reassociate the row itself.
            if(loser){Statement sources(impl_->db,"INSERT INTO review_sources SELECT ?1,source_batch,source_ordinal,ledger_batch,ledger_ordinal,?2,?3 FROM source_associations WHERE ledger_batch=?4 AND ledger_ordinal=?5");sources.text(1,operation);sources.text(2,survivor->batch);sources.integer(3,integer(survivor->ordinal));sources.text(4,row.identity.batch);sources.integer(5,integer(row.identity.ordinal));sources.done();}
            if(!row.committed || loser)write_review_row(operation,next(),row.identity,row.draft,{loser?imports::Disposition::duplicate:imports::Disposition::include,loser?survivor:std::nullopt},!loser);
        }
        impl_->cleaning=true;
        Statement ss(impl_->db,"SELECT source_batch,source_ordinal,result_batch,result_ordinal FROM review_sources WHERE answer=?");ss.text(1,operation);
        while(ss.row()){Statement del(impl_->db,"DELETE FROM source_associations WHERE source_batch=? AND source_ordinal=?");del.text(1,ss.bytes(0));del.integer(2,ss.integer(1));del.done();Statement add(impl_->db,"INSERT INTO source_associations VALUES(?,?,?,?)");add.text(1,ss.bytes(2));add.integer(2,ss.integer(3));add.text(3,ss.bytes(0));add.integer(4,ss.integer(1));add.done();}
        impl_->cleaning=scope.cleaning;
    }else{
        const auto& origin=question->rows.front();
        for(const auto& row:question->rows)choice(1,row.identity,row.identity==origin.identity);
        if(answer.action==app::ReviewAction::link){
            if(selected.size()!=2 || !selected.contains(origin.identity))fail(SQLITE_CONSTRAINT,"Select one counterpart");
            auto left=origin;auto right=*std::find_if(chosen.begin(),chosen.end(),[&](const auto& r){return r.identity!=origin.identity;});
            const auto allocation=[](const app::ReviewTransaction& row,const std::string& name)->Allocation {
                const auto& aa=row.draft.transaction.allocations();if(name.empty() && aa.size()==1)return aa.front();
                const auto it=std::find_if(aa.begin(),aa.end(),[&](const auto& a){return a.identity==name;});if(it==aa.end())fail(SQLITE_CONSTRAINT,"Choose the split to link");return *it;
            };
            const auto prior=all_transfers();
            auto a=allocation(left,answer.left_allocation),b=allocation(right,answer.right_allocation);
            if(a.amount.currency()!=b.amount.currency() || a.amount.units()==0 || b.amount.units()==0 || (a.amount.units()<0)==(b.amount.units()<0))fail(SQLITE_CONSTRAINT,"Choose opposite amounts in the same currency");
            const auto& outgoing=a.amount.units()<0?a:b;const auto destination_account=a.amount.units()<0?right.account:left.account;
            const auto destination_name=transfer_name(outgoing.category);
            if(review_opening_balance(left.draft) || review_opening_balance(right.draft) || !review_link_category(a.category,right.account) || !review_link_category(b.category,left.account) || imports::posting_distance(left.draft.date,right.draft.date)>7 || !imports::link_amount_candidate(a.amount,b.amount,destination_name && resolve_account_name(*destination_name)==destination_account))fail(SQLITE_CONSTRAINT,"These allocations do not meet this suggestion's matching policy; use explicit manual Link instead");
            const auto magnitude=[](std::int64_t n)->std::uint64_t{return n<0?std::uint64_t(-(n+1))+1:std::uint64_t(n);};
            if(magnitude(a.amount.units())!=magnitude(b.amount.units())){
                if(!answer.split_difference)fail(SQLITE_CONSTRAINT,"Confirm how to categorise the difference");
                auto& large=magnitude(a.amount.units())>magnitude(b.amount.units())?left:right;
                auto& part=magnitude(a.amount.units())>magnitude(b.amount.units())?a:b;
                const auto& small=magnitude(a.amount.units())>magnitude(b.amount.units())?b:a;
                const auto common=Money(-small.amount.units(),part.amount.currency());const auto remainder=part.amount-common;
                std::optional<app::TransferView> generated;
                for(const auto& v:prior)if(!v.link.unresolved && v.link.origin.endpoint.entry==large.identity && v.link.origin.endpoint.allocation==part.identity && !v.link.destination.independent_evidence && !v.link.destination.ledger_entry && !v.link.destination.attached_evidence && !v.link.destination.proposed_evidence)generated=v;
                if(transfer_linked(large.identity) && !generated)fail(SQLITE_CONSTRAINT,"Resolve the existing link before changing its allocation");
                std::string category;std::optional<CategoryBinding> binding;
                if(!answer.remainder_category.empty()){const auto display=resolve_category(answer.remainder_category);if(!display.assignable)fail(SQLITE_CONSTRAINT,"Choose an available category");category=display.path;binding=CategoryBinding{answer.remainder_category,catalog_sequence(impl_->db)};}
                auto aa=large.draft.transaction.allocations();for(auto& item:aa)if(item.identity==part.identity)item.amount=common;
                Allocation extra{category,"",remainder,binding,std::string(operation)+"-remainder"};extra.category_owner=FieldOwnership::manual;extra.memo_owner=FieldOwnership::manual;aa.push_back(extra);
                large.draft.transaction=large.draft.transaction.corrected(large.draft.transaction.effective_total(),std::move(aa));
                impl_->selected_account=large.account;write_review_row(operation,next(),large.identity,large.draft,{imports::Disposition::include,{}},true);part.amount=common;
                if(generated){
                    app::TransferRequest resize{};resize.action=app::TransferAction::resize_generated;resize.link=generated->link.identity;resize.amount=common;resize.expected_sequence=transfer_sequence();
                    // The local generated amount belongs to the destination account.
                    impl_->selected_account=generated->link.destination.endpoint.account;impl_->composing_review=true;apply_transfer(next(),resize);impl_->composing_review=false;
                }
            }
            // If both imported sides independently generated placeholders, retire
            // the second relationship before joining the two real postings.
            std::optional<app::TransferView> first_generated,second_generated;
            for(const auto& value:all_transfers())if(!value.link.unresolved && value.link.origin.state!=transfers::State::removed && !value.link.destination.independent_evidence && !value.link.destination.ledger_entry && !value.link.destination.attached_evidence && !value.link.destination.proposed_evidence){
                if(value.link.origin.endpoint.entry==left.identity && value.link.origin.endpoint.allocation==a.identity)first_generated=value;
                if(value.link.origin.endpoint.entry==right.identity && value.link.origin.endpoint.allocation==b.identity)second_generated=value;
            }
            if(first_generated && second_generated && first_generated->link.identity!=second_generated->link.identity){
                app::TransferRequest release{};release.action=app::TransferAction::release_generated;release.link=second_generated->link.identity;release.expected_sequence=transfer_sequence();
                impl_->selected_account=second_generated->link.destination.endpoint.account;impl_->composing_review=true;apply_transfer(next(),release);impl_->composing_review=false;
            }
            app::TransferRequest request{};request.action=app::TransferAction::merge;request.link=std::string(operation)+"-link";request.kept=std::string(operation)+"-kept";request.expected_sequence=transfer_sequence();
            request.left=transfers::AllocationFact{{left.account,left.identity,a.identity},a.amount,left.draft.date,left.committed?transfers::State::committed:transfers::State::draft,true,false,false};
            request.right=transfers::AllocationFact{{right.account,right.identity,b.identity},b.amount,right.draft.date,right.committed?transfers::State::committed:transfers::State::draft,true,false,false};
            for(auto* fact:{&*request.left,&*request.right}){const bool manual=batch(impl_->db,fact->endpoint.entry.batch).manual;fact->imported=!manual;fact->manually_entered=manual;fact->ledger_entry=manual;}
            request.batch_revision=batch(impl_->db,left.identity.batch).revision;request.right_revision=batch(impl_->db,right.identity.batch).revision;
            impl_->selected_account=left.account;
            for(const auto& v:all_transfers())if(!v.link.unresolved && v.link.origin.state!=transfers::State::removed && (v.link.origin.endpoint==request.left->endpoint || v.link.origin.endpoint==request.right->endpoint)){request.link=v.link.identity;if(v.link.destination.state==transfers::State::committed && !v.link.destination.independent_evidence && !v.link.destination.ledger_entry)impl_->selected_account=v.link.destination.endpoint.account;}
            const auto link_operation=next();impl_->composing_review=true;apply_transfer(link_operation,request);impl_->composing_review=false;
            for(const auto& value:all_transfers()){
                const auto old=std::find_if(prior.begin(),prior.end(),[&](const auto& v){return v.link.identity==value.link.identity;});const auto payload=transfer_codec::encode(value);
                if(old!=prior.end() && payload==transfer_codec::encode(*old))continue;
                Statement h(impl_->db,"INSERT INTO review_link_history VALUES(?,?,?,?,?,?)");h.text(1,operation);h.text(2,value.link.identity);if(old!=prior.end())h.blob(3,transfer_codec::encode(*old));h.blob(4,payload);Statement saved_link(impl_->db,"SELECT l.id FROM ledger_operations l JOIN transfer_heads t ON t.sequence=l.sequence WHERE t.identity=?");saved_link.text(1,value.link.identity);if(!saved_link.row())fail(SQLITE_CORRUPT);h.text(5,saved_link.bytes(0));h.integer(6,old==prior.end()?0:old->sequence);h.done();
            }
        }
    }
    if(impl_->automatic_review){
        const auto kept=survivor.value_or(chosen.front().identity);
        if(!preview_unmerge({kept}).available)fail(SQLITE_CONSTRAINT,"This match needs review because it cannot be unmerged. No automatic change was saved.");
    }
    if(parent.empty() && !impl_->enclosing_automatic_review){
        Statement stack(impl_->db,"INSERT INTO review_stack VALUES(?,?)");stack.text(1,operation);stack.integer(2,answer.generation+1);stack.done();
        impl_->pending_review_action=operation;
        const RetainedRowReads endpoints{cache_changes,std::move(selected)};
        finish([&]{transaction->commit();},false,false,nullptr,same?&endpoints:nullptr);
        if(same)retain_review_ledger_entries(*impl_,cache_changes,endpoints.changed);
    }
    return {std::string(operation)};
}
std::optional<std::string> ImportStore::active_unmerge(const std::vector<imports::Occurrence>& selected) const {
    if(selected.size()!=1)return {};
    const auto& survivor=selected.front();
    Statement rows(impl_->db,"SELECT DISTINCT answer FROM review_merges WHERE target_batch=? AND target_ordinal=? AND NOT EXISTS(SELECT 1 FROM review_undos u WHERE u.answer=review_merges.answer)");
    rows.text(1,survivor.batch);rows.integer(2,integer(survivor.ordinal));
    std::vector<std::string> answers;while(rows.row())answers.push_back(rows.bytes(0));
    if(answers.size()!=1)return {};
    const auto& answer=answers.front();
    Statement targets(impl_->db,"SELECT batch,ordinal,target_batch,target_ordinal FROM review_merges WHERE answer=?");targets.text(1,answer);
    bool any=false;
    while(targets.row()){
        any=true;
        if(targets.bytes(2)!=survivor.batch || targets.integer(3)!=integer(survivor.ordinal))return {};
        const imports::Occurrence loser{targets.bytes(0),static_cast<std::size_t>(targets.integer(1))};
        if(transaction_accepted(loser))return {};
        Statement record(impl_->db,"SELECT 1 FROM records WHERE batch=? AND ordinal=?");record.text(1,loser.batch);record.integer(2,integer(loser.ordinal));if(!record.row())return {};
        Statement decision(impl_->db,"SELECT decision,duplicate_batch,duplicate_ordinal FROM versions WHERE batch=? AND ordinal=? ORDER BY revision DESC LIMIT 1");
        decision.text(1,loser.batch);decision.integer(2,integer(loser.ordinal));
        if(!decision.row() || decision.integer(0)!=static_cast<int>(imports::Disposition::duplicate) || decision.bytes(1)!=survivor.batch || decision.integer(2)!=integer(survivor.ordinal))return {};
    }
    if(!any)return {};
    Statement sources(impl_->db,"SELECT source_batch,source_ordinal,result_batch,result_ordinal FROM review_sources WHERE answer=?");sources.text(1,answer);
    while(sources.row()){
        Statement current(impl_->db,"SELECT ledger_batch,ledger_ordinal FROM source_associations WHERE source_batch=? AND source_ordinal=?");
        current.text(1,sources.bytes(0));current.integer(2,sources.integer(1));
        if(!current.row() || current.bytes(0)!=sources.bytes(2) || current.integer(1)!=sources.integer(3))return {};
    }
    return answer;
}
std::optional<ImportStore::LinkUnmergePlan> ImportStore::link_unmerge_plan(const std::vector<imports::Occurrence>& selected,std::string_view identity) const {
    if(selected.size()!=1)return {};
    const auto& id=selected.front();
    // Accept commits the bank lines. Restoring the earlier link must keep those
    // lines committed and bring the extra entry back unaccepted.
    const auto keep_acceptance=[&](transfers::Link link){
        const auto fix=[&](transfers::Side& side){if(side.state==transfers::State::removed || side.endpoint.entry.batch.starts_with("~transfer-"))return;if(transaction_accepted(side.endpoint.entry))side.state=transfers::State::committed;};
        fix(link.origin);fix(link.destination);return link;
    };
    const auto kept=[](const transfers::Side& side){return side.independent_evidence || side.ledger_entry;};
    const auto transfers=all_transfers();
    std::optional<app::TransferView> current;
    for(const auto& value:transfers){
        const auto& link=value.link;
        if(!identity.empty() && link.identity!=identity)continue;
        if(link.unresolved || link.destination_released || link.origin.state==transfers::State::removed || link.destination.state==transfers::State::removed)continue;
        if(!kept(link.origin) || !kept(link.destination))continue;
        if(link.origin.endpoint.entry!=id && link.destination.endpoint.entry!=id)continue;
        if(current)return {};
        current=value;
    }
    if(!current)return {};
    const auto generated=[](const transfers::Side& side){return side.state!=transfers::State::removed && side.endpoint.entry.batch.starts_with("~transfer-");};
    const auto kept_entries=[&](const transfers::Link& link){std::set<imports::Occurrence> ids;const auto add=[&](const transfers::Side& side){if(kept(side) && side.state!=transfers::State::removed)ids.insert(side.endpoint.entry);};add(link.origin);add(link.destination);return ids;};
    const auto same_banks=[&](const transfers::Link& left,const transfers::Link& right){return kept_entries(left)==kept_entries(right);};
    std::map<std::string,app::TransferView> heads;for(const auto& value:transfers)heads.emplace(value.link.identity,value);
    auto steps_for=[&](std::string_view answer)->std::optional<std::vector<LinkUnmergeStep>>{
        Statement rows(impl_->db,"SELECT identity,prior_payload,result_payload FROM review_link_history WHERE answer=?");rows.text(1,answer);
        std::vector<LinkUnmergeStep> steps;bool any=false;
        while(rows.row()){
            any=true;const auto found=heads.find(rows.bytes(0));if(found==heads.end())return {};
            // Acceptance is the only later change that historical restoration may
            // absorb. Check every affected relationship, including released ones.
            auto recorded=transfer_codec::view(rows.bytes(2));
            recorded.link=keep_acceptance(recorded.link);
            if(transfer_codec::encode(recorded)!=transfer_codec::encode(found->second))return {};
            LinkUnmergeStep step{found->second,found->second,1};
            if(rows.null(1)){try{step.next.link=separate_kept_link(step.current.link);step.mode=0;}catch(const transfers::TransferError&){try{auto undone=step.current;undo_new_relationship(undone);step.next=undone;step.mode=1;}catch(const transfers::TransferError&){return {};}}}
            else {try{step.next=transfer_codec::view(rows.bytes(1));}catch(const ImportError&){return {};}catch(const transfers::TransferError&){return {};}step.mode=1;}
            step.next.link=keep_acceptance(step.next.link);
            steps.push_back(std::move(step));
        }
        if(!any)return {};
        return steps;
    };
    auto revives=[&](const std::vector<LinkUnmergeStep>& steps){std::vector<std::int64_t> accounts;for(const auto& step:steps)for(const auto* side:{&step.next.link.origin,&step.next.link.destination})if(generated(*side)){const bool still=(generated(step.current.link.origin)&&step.current.link.origin.endpoint.entry==side->endpoint.entry)||(generated(step.current.link.destination)&&step.current.link.destination.endpoint.entry==side->endpoint.entry);if(!still)accounts.push_back(side->endpoint.account);}std::sort(accounts.begin(),accounts.end());accounts.erase(std::unique(accounts.begin(),accounts.end()),accounts.end());return accounts;};
    Statement history(impl_->db,"SELECT a.id,h.result_payload FROM review_link_history h JOIN review_answers a ON a.id=h.answer WHERE h.identity=? AND NOT EXISTS(SELECT 1 FROM review_undos u WHERE u.answer=h.answer) ORDER BY a.sequence DESC");
    history.text(1,current->link.identity);
    LinkUnmergePlan plan;plan.selection_request="selection:"+review_key(id);
    bool saw_exact=false,separable_kept=false;std::string separable_answer;
    while(history.row()){
        const auto result_bytes=history.bytes(1);
        std::optional<app::TransferView> result;try{result=transfer_codec::view(result_bytes);}catch(const ImportError&){continue;}catch(const transfers::TransferError&){continue;}
        if(result_bytes!=transfer_codec::encode(*current) && !same_banks(result->link,current->link))continue;
        if(result_bytes==transfer_codec::encode(*current)){saw_exact=true;separable_answer=history.bytes(0);}
        auto steps=steps_for(history.bytes(0));if(!steps)return {};
        const auto accounts=revives(*steps);if(accounts.empty()){separable_kept=true;if(separable_answer.empty())separable_answer=history.bytes(0);continue;}
        plan.steps=std::move(*steps);plan.restores_generated=true;plan.source_answer=history.bytes(0);
        std::string where;for(const auto account:accounts){if(!where.empty())where+=" and ";where+=account==impl_->selected_account?"this account":account_by_id(account).name;}
        plan.restored_where=where;break;
    }
    if(plan.steps.empty()){
        if(!saw_exact && !separable_kept){Statement any(impl_->db,"SELECT 1 FROM review_link_history WHERE identity=? AND NOT EXISTS(SELECT 1 FROM review_undos u WHERE u.answer=review_link_history.answer)");any.text(1,current->link.identity);if(any.row())return {};}
        try{LinkUnmergeStep step{*current,*current,0};step.next.link=separate_kept_link(current->link);plan.steps.push_back(std::move(step));plan.source_answer=separable_answer;}catch(const transfers::TransferError&){return {};}
    }
    std::vector<app::TransferView> next;next.reserve(plan.steps.size());
    for(const auto& step:plan.steps)next.push_back(step.next);
    std::vector<std::size_t> order;
    if(!ordered_link_writes(transfers,next,order))return {};
    std::vector<LinkUnmergeStep> arranged;arranged.reserve(order.size());
    for(const auto index:order)arranged.push_back(std::move(plan.steps[index]));
    plan.steps=std::move(arranged);
    return plan;
}
app::UnmergePreview ImportStore::preview_unmerge(const std::vector<imports::Occurrence>& selected) const {
    // Restore the duplicate posting before offering to separate its survivor's link.
    if(active_unmerge(selected))return {true,{}};
    const auto plan=link_unmerge_plan(selected);
    if(!plan)return {};
    if(!plan->restores_generated)return {true,"Unmerge this link? Both transactions stay, and they will no longer be one transfer."};
    const auto several=plan->restored_where.find(" and ")!=std::string::npos;
    auto notice=std::string("Unmerge this payment? The removed ")+(several?"rows come":"row comes")+" back in "+plan->restored_where+", so the merge is split again.";
    if(transaction_accepted(selected.front()))notice+=" Those rows are not accepted, and the payments stay accepted.";
    return {true,std::move(notice)};
}
bool ImportStore::can_unmerge(const std::vector<imports::Occurrence>& selected) const {return preview_unmerge(selected).available;}
std::string ImportStore::unmerge_notice(const std::vector<imports::Occurrence>& selected) const {return preview_unmerge(selected).notice;}
std::set<imports::Occurrence> ImportStore::write_unmerge_links(std::string_view operation,const LinkUnmergePlan& plan,std::string_view source) {
    Statement receipt(impl_->db,"INSERT INTO review_answers VALUES(?,(SELECT coalesce(max(sequence),0)+1 FROM review_answers),0,?,?,?)");
    receipt.text(1,operation);receipt.text(2,source.empty()?"unmerge-link":"import-reopen-link");
    receipt.text(3,source.empty()?std::string_view(plan.selection_request):source);receipt.integer(4,ledger_edit_generation());receipt.done();
    auto working=all_transfers();
    std::set<imports::Occurrence> touched;
    std::size_t serial=0;
    for(const auto& step:plan.steps){
        const auto child=std::string(operation)+"-link-"+std::to_string(serial++);
        Statement recorded(impl_->db,"INSERT INTO review_link_history VALUES(?,?,?,?,?,?)");
        recorded.text(1,operation);recorded.text(2,step.current.link.identity);recorded.blob(3,transfer_codec::encode(step.current));recorded.blob(4,transfer_codec::encode(step.next));recorded.text(5,child);recorded.integer(6,step.current.sequence);recorded.done();
        const auto account_delta=[&](std::int64_t account){const auto currency=account_by_id(account).currency;return local_total({step.next},account,currency,false)-local_total({step.current},account,currency,false);};
        const auto origin_delta=account_delta(step.next.link.origin.endpoint.account);const auto destination_delta=account_delta(step.next.link.destination.endpoint.account);
        if(origin_delta.units()!=0 && destination_delta.units()!=0)fail(SQLITE_CONSTRAINT,"Undo this link from Change history while the file is open.");
        impl_->selected_account=origin_delta.units()!=0?step.next.link.origin.endpoint.account:step.current.link.origin.endpoint.account;
        const auto before=committed_balance();
        for(auto& value:working)if(value.link.identity==step.next.link.identity)value=step.next;
        try{validate_transfer_set(working);}catch(const transfers::TransferError&){fail(SQLITE_CONSTRAINT,"Unmerge could not restore the removed rows.");}
        const auto delta=local_total(working,impl_->selected_account,before.currency(),false)-local_total(all_transfers(),impl_->selected_account,before.currency(),false);
        if(financial_sequence(impl_->db)==INT64_MAX)fail(SQLITE_FULL,"History capacity exhausted");
        const auto sequence=financial_sequence(impl_->db)+1;
        app::TransferRequest transfer{};transfer.action=app::TransferAction::unmerge;transfer.link=step.current.link.identity;transfer.expected_sequence=sequence-1;transfer.mode=step.mode;
        Statement event(impl_->db,"INSERT INTO transfer_events VALUES(?,?,?,?,?)");event.text(1,child);event.integer(2,impl_->selected_account);event.blob(3,transfer_codec::encode(transfer));event.integer(4,delta.units()!=0?1:0);event.integer(5,delta.units());event.done();
        store_transfer(impl_->db,step.next,sequence,false);
        append_financial(impl_->db,child,app::ChangeKind::transfer,{"",0},-1,0,before,delta,before+delta,"",sequence-1,catalog_sequence(impl_->db));
        for(const auto* side:{&step.current.link.origin,&step.current.link.destination,&step.next.link.origin,&step.next.link.destination})touched.insert(side->endpoint.entry);
    }
    return touched;
}
app::ReviewReceipt ImportStore::unmerge_link(std::string_view operation,const LinkUnmergePlan& plan) {
    struct Scope{Impl& state;std::int64_t selected;~Scope(){state.selected_account=selected;}} scope{*impl_,impl_->selected_account};
    const auto cache_changes=sqlite3_total_changes64(impl_->db);
    Atomic transaction(impl_->db);
    const auto touched=write_unmerge_links(operation,plan);
    if(!plan.source_answer.empty()){
        std::string header=plan.source_answer;
        Statement child_question(impl_->db,"SELECT question FROM review_answers WHERE id=?");child_question.text(1,plan.source_answer);
        if(child_question.row() && child_question.bytes(0).starts_with("batch-child:"))header=child_question.bytes(0).substr(std::string("batch-child:").size());
        Statement applied(impl_->db,"SELECT state FROM action_headers WHERE id=?");applied.text(1,header);
        if(applied.row() && applied.integer(0)==static_cast<int>(app::ActionState::applied))
            ActionChain(impl_->db).detached(header,std::string(operation)+"-retire",session_snapshot::digest(plan.selection_request));
    }
    Statement stack(impl_->db,"INSERT INTO review_stack VALUES(?,?)");stack.text(1,operation);stack.integer(2,ledger_edit_generation()+1);stack.done();
    impl_->pending_review_action=operation;
    finish([&]{transaction.commit();});
    retain_review_ledger_entries(*impl_,cache_changes,touched);
    return {std::string(operation)};
}
app::ReviewReceipt ImportStore::unmerge(std::string_view operation,const std::vector<imports::Occurrence>& selected) {
    diag::Span span(diag::Code::review_write);
    identifier(operation);if(operation.size()>72)fail(SQLITE_MISUSE,"Unmerge operation identifier is too long");
    if(const auto prior=review_outcome(operation)){
        Statement saved(impl_->db,"SELECT question,request FROM review_answers WHERE id=?");saved.text(1,operation);
        if(!saved.row() || selected.size()!=1)fail(SQLITE_CONSTRAINT,"Unmerge retry changed its selection");
        const auto question=saved.bytes(0);const auto request=saved.bytes(1);
        bool matches=false;
        if(question=="unmerge"){
            const auto first=request.find('\n');
            const auto expected="\n"+selected.front().batch+"\n"+std::to_string(integer(selected.front().ordinal))+"\n";
            matches=first!=std::string::npos && request.substr(first).starts_with(expected);
        }else if(question=="unmerge-link"){
            matches=request=="selection:"+review_key(selected.front());
            // Older receipts recorded the link identity rather than the selection.
            if(!request.starts_with("selection:")){
                Statement link(impl_->db,"SELECT prior_payload FROM review_link_history WHERE answer=? AND identity=?");link.text(1,operation);link.text(2,request);
                if(link.row()){
                    const auto value=transfer_codec::view(link.bytes(0));
                    matches=value.link.origin.endpoint.entry==selected.front() || value.link.destination.endpoint.entry==selected.front();
                }
            }
        }
        if(!matches)fail(SQLITE_CONSTRAINT,"Operation identity was reused with different content");
        return *prior;
    }
    const auto original=active_unmerge(selected);
    if(!original){
        if(const auto link=link_unmerge_plan(selected))return unmerge_link(operation,*link);
        fail(SQLITE_CONSTRAINT,"Choose one merged or linked transaction.");
    }
    struct Loser {imports::Occurrence id;};
    std::vector<Loser> losers;
    Statement listed(impl_->db,"SELECT batch,ordinal FROM review_merges WHERE answer=? ORDER BY batch,ordinal");listed.text(1,*original);
    while(listed.row())losers.push_back({imports::Occurrence{listed.bytes(0),static_cast<std::size_t>(listed.integer(1))}});
    if(losers.empty())fail(SQLITE_CORRUPT,"Merge details are missing");
    for(const auto& loser:losers) {
        if(batch(impl_->db,loser.id.batch).state!=app::BatchState::committed)continue;
        if(rules_format(impl_->db)) {
            require_writable_account(impl_->db,account_for_batch(loser.id.batch).identity);
            if(generated_match(impl_->db,loser.id))fail(SQLITE_CONSTRAINT,"Unmerge cannot restore a transaction that now matches a transfer.");
            continue;
        }
        if(const auto head=action_head();head && head->kind==app::ActionKind::acceptance) {
            Statement accepted(impl_->db,R"SQL(
                SELECT 1 FROM operations
                WHERE batch=?1 AND (id=?2 OR id IN(SELECT operation FROM acceptance_operations WHERE parent=?2))
            )SQL");
            accepted.text(1,loser.id.batch);accepted.text(2,head->payload);
            if(accepted.row())fail(SQLITE_CONSTRAINT,"The hidden transaction belongs to an accepted import. Undo Accept transactions in Change history, then try Unmerge again.");
        }
        fail(SQLITE_CONSTRAINT,"Unmerge cannot restore the hidden transaction because its import has already been accepted.");
    }
    const auto& survivor=selected.front();
    std::string request=*original+"\n"+survivor.batch+"\n"+std::to_string(integer(survivor.ordinal))+"\n"+std::to_string(losers.size())+"\n";
    for(const auto& loser:losers)request+=loser.id.batch+"\n"+std::to_string(integer(loser.id.ordinal))+"\n";
    struct Scope{Impl& state;std::int64_t selected;bool cleaning;~Scope(){state.selected_account=selected;state.cleaning=cleaning;}} scope{*impl_,impl_->selected_account,impl_->cleaning};
    const auto cache_changes=sqlite3_total_changes64(impl_->db);
    std::set<imports::Occurrence> restored;
    Atomic transaction(impl_->db);
    Statement receipt(impl_->db,"INSERT INTO review_answers VALUES(?,(SELECT coalesce(max(sequence),0)+1 FROM review_answers),0,'unmerge',?,?)");
    receipt.text(1,operation);receipt.text(2,request);receipt.integer(3,ledger_edit_generation());receipt.done();
    struct SourceMove {std::string source_batch;std::int64_t source_ordinal=0;std::string from_batch;std::int64_t from_ordinal=0;std::string to_batch;std::int64_t to_ordinal=0;};
    std::vector<SourceMove> moves;
    Statement sources(impl_->db,"SELECT source_batch,source_ordinal,prior_batch,prior_ordinal,result_batch,result_ordinal FROM review_sources WHERE answer=?");sources.text(1,*original);
    while(sources.row()){
        Statement current(impl_->db,"SELECT ledger_batch,ledger_ordinal FROM source_associations WHERE source_batch=? AND source_ordinal=?");
        current.text(1,sources.bytes(0));current.integer(2,sources.integer(1));if(!current.row() || current.bytes(0)!=sources.bytes(4) || current.integer(1)!=sources.integer(5))fail(SQLITE_CONSTRAINT,"This merge was changed. Undo it from Change history.");
        moves.push_back({sources.bytes(0),sources.integer(1),current.bytes(0),current.integer(1),sources.bytes(2),sources.integer(3)});
    }
    std::size_t child=0;
    for(const auto& loser:losers){
        const auto row=load_row(loser.id,false);if(!row.draft)fail(SQLITE_CORRUPT,"Merged transaction is missing");
        if(batch(impl_->db,loser.id.batch).state==app::BatchState::committed) {
            Statement restore(impl_->db,"INSERT INTO restored_import_rows(answer,merge_answer,batch,ordinal) VALUES(?,?,?,?)");
            restore.text(1,operation);restore.text(2,*original);restore.text(3,loser.id.batch);restore.integer(4,integer(loser.id.ordinal));restore.done();
        }
        write_review_row(operation,std::string(operation)+"-"+std::to_string(++child),loser.id,*row.draft,{imports::Disposition::include,{}},true);
        restored.insert(loser.id);
    }
    (void)balance_for(impl_->selected_account);
    impl_->cleaning=true;
    for(const auto& move:moves){
        Statement recorded(impl_->db,"INSERT INTO review_sources VALUES(?,?,?,?,?,?,?)");
        recorded.text(1,operation);recorded.text(2,move.source_batch);recorded.integer(3,move.source_ordinal);recorded.text(4,move.from_batch);recorded.integer(5,move.from_ordinal);recorded.text(6,move.to_batch);recorded.integer(7,move.to_ordinal);recorded.done();
        Statement now(impl_->db,"SELECT ledger_batch,ledger_ordinal FROM source_associations WHERE source_batch=? AND source_ordinal=?");
        now.text(1,move.source_batch);now.integer(2,move.source_ordinal);
        if(now.row() && now.bytes(0)==move.to_batch && now.integer(1)==move.to_ordinal)continue;
        Statement del(impl_->db,"DELETE FROM source_associations WHERE source_batch=? AND source_ordinal=?");del.text(1,move.source_batch);del.integer(2,move.source_ordinal);del.done();
        Statement add(impl_->db,"INSERT INTO source_associations VALUES(?,?,?,?)");add.text(1,move.to_batch);add.integer(2,move.to_ordinal);add.text(3,move.source_batch);add.integer(4,move.source_ordinal);add.done();
    }
    impl_->cleaning=scope.cleaning;
    Statement clear(impl_->db,"DELETE FROM review_merges WHERE answer=?");clear.text(1,*original);clear.done();
    Statement drop(impl_->db,"DELETE FROM review_stack WHERE answer=?");drop.text(1,*original);drop.done();
    std::string header=*original;
    Statement child_question(impl_->db,"SELECT question FROM review_answers WHERE id=?");child_question.text(1,*original);
    if(child_question.row() && child_question.bytes(0).starts_with("batch-child:"))header=child_question.bytes(0).substr(std::string("batch-child:").size());
    Statement applied(impl_->db,"SELECT state FROM action_headers WHERE id=?");applied.text(1,header);
    if(applied.row() && applied.integer(0)==static_cast<int>(app::ActionState::applied))
        ActionChain(impl_->db).detached(header,std::string(operation)+"-retire",session_snapshot::digest(request));
    Statement stack(impl_->db,"INSERT INTO review_stack VALUES(?,?)");stack.text(1,operation);stack.integer(2,ledger_edit_generation()+1);stack.done();
    impl_->pending_review_action=operation;
    finish([&]{transaction.commit();});
    retain_review_ledger_entries(*impl_,cache_changes,restored);
    return {std::string(operation)};
}
app::ReviewReceipt ImportStore::undo_review(std::string_view operation) {
    ScopedStatements statements(impl_->db);
    session_snapshot::retry(impl_->db,operation,"review-undo",session_snapshot::digest(operation));
    identifier(operation);if(operation.size()>80)fail(SQLITE_MISUSE);if(const auto prior=review_outcome(operation)){Statement saved(impl_->db,"SELECT 1 FROM review_undos WHERE id=?");saved.text(1,operation);if(!saved.row())fail(SQLITE_CONSTRAINT,"Operation identity belongs to another Review command");return *prior;}
    std::string answer;std::int64_t generation=0;bool top_undo=false;
    if(!impl_->undo_target.empty()) {
        Statement chosen(impl_->db,"SELECT generation FROM review_stack WHERE answer=?");chosen.text(1,impl_->undo_target);
        if(!chosen.row())fail(SQLITE_CONSTRAINT,"There is no Review decision to undo");
        answer=impl_->undo_target;generation=chosen.integer(0);
        Statement top(impl_->db,"SELECT answer FROM review_stack ORDER BY (SELECT sequence FROM review_answers WHERE id=answer) DESC LIMIT 1");
        top_undo=top.row() && top.bytes(0)==answer;
    } else {
        Statement top(impl_->db,"SELECT answer,generation FROM review_stack ORDER BY (SELECT sequence FROM review_answers WHERE id=answer) DESC LIMIT 1");
        if(!top.row())fail(SQLITE_CONSTRAINT,"There is no Review decision to undo");
        answer=top.bytes(0);generation=top.integer(1);top_undo=true;
        const auto common_head=action_head();
        if(!common_head || common_head->id!=answer)fail(SQLITE_CONSTRAINT,"Undo the latest action first.");
        if(!impl_->undo_token) {
            const auto result=undo_action(operation,preview_undo(answer,action_token()));
            return {result.operation};
        }
    }
    if(generation==INT64_MAX)fail(SQLITE_FULL,"Revision capacity exhausted");
    struct Scope{Impl& state;std::int64_t selected;bool cleaning;~Scope(){state.selected_account=selected;state.cleaning=cleaning;}} scope{*impl_,impl_->selected_account,impl_->cleaning};
    const auto cache_changes=sqlite3_total_changes64(impl_->db);
    std::set<imports::Occurrence> cache_changed;
    Statement cache_rows(impl_->db,"SELECT batch,ordinal FROM review_choices WHERE answer=? AND kind=0");cache_rows.text(1,answer);
    while(cache_rows.row())cache_changed.insert({cache_rows.bytes(0),static_cast<std::size_t>(cache_rows.integer(1))});
    Atomic transaction(impl_->db,impl_->undo_joined?&impl_->undo_depth:nullptr);
    Statement parent(impl_->db,"SELECT question,request,action FROM review_answers WHERE id=?");parent.text(1,answer);if(!parent.row())fail(SQLITE_CORRUPT);
    Statement children(impl_->db,"SELECT id,request FROM review_answers WHERE question=? ORDER BY sequence");children.text(1,"batch-child:"+answer);
    std::vector<std::string> ids;std::string encoded="batch:";
    while(children.row()){
        ids.push_back(children.bytes(0));const auto request=children.bytes(1);encoded+=std::to_string(request.size())+":"+request;
        if(ids.back()!=answer+"-group-"+std::to_string(ids.size()))fail(SQLITE_CORRUPT,"Batch Review history is inconsistent");
    }
    if(parent.bytes(0)=="batch"?(ids.empty() || encoded!=parent.bytes(1)):!ids.empty())fail(SQLITE_CORRUPT,"Batch Review history is incomplete");
    std::reverse(ids.begin(),ids.end());
    restore_review_answer(operation,answer);
    if(parent.bytes(0)=="ledger-delete"){
        Statement unlink(impl_->db,"SELECT id,request FROM review_answers WHERE question=?");unlink.text(1,"ledger-delete-links:"+answer);
        if(unlink.row()){
            if(unlink.bytes(0)!=answer+"-unlink" || unlink.bytes(1)!=parent.bytes(1))fail(SQLITE_CORRUPT,"Deletion history is inconsistent");
            restore_review_answer(std::string(operation)+"-unlink",unlink.bytes(0));
            if(unlink.row())fail(SQLITE_CORRUPT,"Deletion history is inconsistent");
        }
        Statement kept(impl_->db,"SELECT id,request FROM review_answers WHERE question=?");kept.text(1,"ledger-delete-kept:"+answer);
        if(kept.row()){
            if(kept.bytes(0)!=answer+"-kept" || kept.bytes(1)!=parent.bytes(1))fail(SQLITE_CORRUPT,"Deletion history is inconsistent");
            restore_review_answer(std::string(operation)+"-kept",kept.bytes(0));
            if(kept.row())fail(SQLITE_CORRUPT,"Deletion history is inconsistent");
        }
    }
    std::size_t child=0;for(const auto& id:ids)restore_review_answer(std::string(operation)+"-group-"+std::to_string(++child),id);
    if(impl_->legacy_undo_finalize)impl_->legacy_undo_finalize();
    Statement pop(impl_->db,"DELETE FROM review_stack WHERE answer=?");pop.text(1,answer);pop.done();
    // Reversing the top decision makes the preceding stack entry current again.
    if(top_undo){Statement prior(impl_->db,"UPDATE review_stack SET generation=? WHERE answer=(SELECT answer FROM review_stack ORDER BY (SELECT sequence FROM review_answers WHERE id=answer) DESC LIMIT 1) AND generation=(SELECT generation FROM review_answers WHERE id=?2)");prior.integer(1,generation+1);prior.text(2,answer);prior.done();}
    const bool same=(parent.integer(2)==0 || parent.integer(2)==1) && (parent.bytes(0).starts_with("same:") || parent.bytes(0)=="selected");
    const RetainedRowReads endpoints{cache_changes,std::move(cache_changed)};
    finish([&]{transaction.commit();},false,false,nullptr,same?&endpoints:nullptr);
    if(same)retain_review_ledger_entries(*impl_,cache_changes,endpoints.changed);
    return {std::string(operation)};
}

void ImportStore::restore_review_answer(std::string_view operation,std::string_view answer) {
    const auto prior_cleaning=impl_->cleaning;
    Statement receipt(impl_->db,"INSERT INTO review_undos VALUES(?,?)");receipt.text(1,operation);receipt.text(2,answer);receipt.done();
    {Statement exclusion(impl_->db,"SELECT e.identity,e.field,e.expression,e.account,e.regex,e.removed,e.sequence FROM link_exclusion_events e JOIN review_answers a ON a.id=e.operation WHERE e.operation=? AND a.question='review-exclusion'");exclusion.text(1,answer);
     if(exclusion.row()){
        const auto identity=exclusion.bytes(0);auto field=exclusion.bytes(1),expression=exclusion.bytes(2);auto account=exclusion.integer(3),regex=exclusion.integer(4),removed=std::int64_t{1};
        Statement previous(impl_->db,"SELECT field,expression,account,regex,removed FROM link_exclusion_events WHERE identity=? AND sequence<? ORDER BY sequence DESC LIMIT 1");previous.text(1,identity);previous.integer(2,exclusion.integer(6));
        if(previous.row()){field=previous.bytes(0);expression=previous.bytes(1);account=previous.integer(2);regex=previous.integer(3);removed=previous.integer(4);}
        Statement inverse(impl_->db,"INSERT INTO link_exclusion_events VALUES(?,(SELECT coalesce(max(sequence),0)+1 FROM link_exclusion_events),?,?,?,?,?,?,?)");inverse.text(1,std::string(operation)+"-exclusion");inverse.text(2,identity);inverse.text(3,field);inverse.text(4,expression);inverse.integer(5,account);inverse.integer(6,regex);inverse.integer(7,removed);inverse.integer(8,ledger_edit_generation());inverse.done();
     }}
    // Restore transfer relationships first, then allocation snapshots. All writes
    // remain inside this single transaction, so no intermediate state is visible.
    Statement links(impl_->db,"SELECT identity,prior_payload,result_payload,operation,prior_sequence FROM review_link_history WHERE answer=?");links.text(1,answer);
    std::vector<app::TransferView> restored;
    std::map<std::string,std::pair<std::int64_t,std::int64_t>> link_lineage;
    while(links.row()){
        Statement original(impl_->db,"SELECT l.sequence,h.sequence,(SELECT coalesce(max(v.sequence),0) FROM transfer_versions v WHERE v.identity=h.identity AND v.sequence<l.sequence) FROM ledger_operations l JOIN transfer_heads h ON h.identity=?2 WHERE l.id=?1");original.text(1,links.bytes(3));original.text(2,links.bytes(0));
        if(!original.row() || !review_restores_link(impl_->db,links.bytes(0),original.integer(1),original.integer(0)))fail(SQLITE_CONSTRAINT,"Undo later transfer changes first.");
        link_lineage.emplace(links.bytes(0),std::pair{original.integer(1),links.integer(4)});
        auto view=transfer_codec::view(links.bytes(2));
        if(!links.null(1))view=transfer_codec::view(links.bytes(1));
        else {undo_new_relationship(view);}
        restored.push_back(std::move(view));
    }
    if(!restored.empty()){
        const auto current=all_transfers();
        auto working=current;std::map<std::int64_t,Money> link_balances;
        Statement link_question(impl_->db,"SELECT question FROM review_answers WHERE id=?");link_question.text(1,answer);
        if(!link_question.row())fail(SQLITE_CORRUPT);
        const auto question=link_question.bytes(0);
        const bool is_unmerge=question=="unmerge-link" || question=="import-reopen-link";
        const bool is_acceptance=question=="acceptance";
        if(is_acceptance) {
            // Sibling splits change state together at commit. Take each
            // account's initial balance before writing any of their versions.
            std::set<std::int64_t> accounts;
            for(const auto& value:restored) {
                accounts.insert(value.link.origin.endpoint.account);
                accounts.insert(value.link.destination.endpoint.account);
            }
            for(const auto account:accounts)link_balances.emplace(account,committed_for(account));
        }
        Statement editor_link(impl_->db,"SELECT e.request FROM review_members m JOIN transfer_events e ON e.operation=m.child WHERE m.answer=? AND m.committed=0");
        editor_link.text(1,answer);
        const bool is_manual_edit=editor_link.row() && transfer_codec::request(editor_link.bytes(0)).origin.has_value();
        if(is_unmerge){
            std::vector<std::size_t> order;
            if(!ordered_link_writes(current,restored,order))fail(SQLITE_CONSTRAINT,"This unmerge cannot be undone.");
            std::vector<app::TransferView> arranged;arranged.reserve(order.size());
            for(const auto index:order)arranged.push_back(std::move(restored[index]));
            restored=std::move(arranged);
        }else{
        const auto active_count=[&](const app::TransferView& value){const auto found=std::find_if(current.begin(),current.end(),[&](const auto& v){return v.link.identity==value.link.identity;});if(found==current.end())fail(SQLITE_CORRUPT);return int(found->link.origin.state!=transfers::State::removed)+int(found->link.destination.state!=transfers::State::removed);};
        std::stable_sort(restored.begin(),restored.end(),[&](const auto& a,const auto& b){
            if(is_manual_edit){
                const bool a_new=link_lineage.at(a.link.identity).second==0;
                const bool b_new=link_lineage.at(b.link.identity).second==0;
                if(a_new!=b_new)return a_new;
            }
            return active_count(a)>active_count(b);
        });
        }
        std::size_t link_serial=0;
        for(const auto& target:restored){
            const auto initial=std::find_if(working.begin(),working.end(),[&](const auto& v){return v.link.identity==target.link.identity;});if(initial==working.end())fail(SQLITE_CORRUPT);
            const auto origin_account=target.link.origin.endpoint.account,destination_account=target.link.destination.endpoint.account;
            const bool two_accounts=(local_total({target},origin_account,account_by_id(origin_account).currency,false)-local_total({*initial},origin_account,account_by_id(origin_account).currency,false)).units()!=0 && (local_total({target},destination_account,account_by_id(destination_account).currency,false)-local_total({*initial},destination_account,account_by_id(destination_account).currency,false)).units()!=0;
            auto intermediate=target;intermediate.link.destination=initial->link.destination;
            std::int64_t intermediate_sequence=0;
            for(int stage=two_accounts?1:0;stage<=(two_accounts?2:0);++stage){
            const auto& view=stage==1?intermediate:target;
            const auto old=std::find_if(working.begin(),working.end(),[&](const auto& v){return v.link.identity==view.link.identity;});if(old==working.end())fail(SQLITE_CORRUPT);
            const auto origin=view.link.origin.endpoint.account,destination=view.link.destination.endpoint.account;
            const auto origin_currency=account_by_id(origin).currency;
            const auto origin_delta=local_total({view},origin,origin_currency,false)-local_total({*old},origin,origin_currency,false);
            impl_->selected_account=origin_delta.units()!=0?origin:destination;
            if(origin_delta.units()!=0 && (local_total({view},destination,account_by_id(destination).currency,false)-local_total({*old},destination,account_by_id(destination).currency,false)).units()!=0)fail(SQLITE_CORRUPT,"A transfer Undo changes two account balances at once");
            auto balance=link_balances.find(impl_->selected_account);if(balance==link_balances.end())balance=link_balances.emplace(impl_->selected_account,committed_balance()).first;
            const auto before=balance->second;
            const auto prior_local=local_total(working,impl_->selected_account,before.currency(),false);
            for(auto& value:working)if(value.link.identity==view.link.identity)value=view;
            if(!is_acceptance)validate_transfer_set(working);
            const auto delta=local_total(working,impl_->selected_account,before.currency(),false)-prior_local;
            balance->second=before+delta;
            const auto previous_sequence=financial_sequence(impl_->db);if(previous_sequence==INT64_MAX)fail(SQLITE_FULL,"History capacity exhausted");const auto sequence=previous_sequence+1;
            const auto child=std::string(operation)+"-links-"+std::to_string(++link_serial);
            app::TransferRequest request{};request.action=app::TransferAction::review_undo;request.link=answer;request.allocation=view.link.identity;request.expected_sequence=sequence-1;request.mode=stage;
            Statement event(impl_->db,"INSERT INTO transfer_events VALUES(?,?,?,?,?)");event.text(1,child);event.integer(2,impl_->selected_account);event.blob(3,transfer_codec::encode(request));event.integer(4,delta.units()!=0?1:0);event.integer(5,delta.units());event.done();
            store_transfer(impl_->db,view,sequence,false);
            const auto lineage=link_lineage.at(view.link.identity);
            if(stage==1)intermediate_sequence=sequence;
            else { Statement restoration(impl_->db,"INSERT INTO review_link_restorations VALUES(?,?,?,?,?,?)");restoration.text(1,operation);restoration.text(2,view.link.identity);restoration.integer(3,lineage.first);restoration.integer(4,sequence);restoration.integer(5,lineage.second);restoration.integer(6,intermediate_sequence);restoration.done();}
            append_financial(impl_->db,child,app::ChangeKind::transfer,{"",0},-1,0,before,delta,before+delta,"",sequence-1,catalog_sequence(impl_->db));
            }
        }
        if(is_acceptance)validate_transfer_set(working);
    }
    Statement edit(impl_->db,"SELECT 1 FROM review_answers WHERE id=? AND (question IN('ledger-edit','ledger-edit-batch','ledger-delete','rules-account') OR question LIKE 'ledger-delete-kept:%')");edit.text(1,answer);const bool editor_undo=edit.row();
    Statement rules_group(impl_->db,"SELECT 1 FROM review_answers WHERE id=? AND question='rules-account'");rules_group.text(1,answer);const bool rules_undo=rules_group.row();
    std::map<std::int64_t,Money> rule_balances, balances;
    std::size_t serial=0;
    Statement root_kind(impl_->db,"SELECT question FROM review_answers WHERE id=?");root_kind.text(1,answer);if(!root_kind.row())fail(SQLITE_CORRUPT);
    const bool direct=root_kind.bytes(0)=="ledger-committed" || (root_kind.bytes(0)=="ledger-edit" && impl_->legacy_undo_domain=="committed");
    const bool grouped=root_kind.bytes(0)=="ledger-bulk" || root_kind.bytes(0)=="rules-reapply";
    const auto next_child=[&]{if(direct)return std::string(operation);if(grouped){const auto index=serial++;return index==0?std::string(operation):std::string(operation)+"-"+std::to_string(index);}return std::string(operation)+"-"+std::to_string(++serial);};
    Statement members(impl_->db,grouped?"SELECT batch,ordinal,committed,prior,result,child FROM review_members WHERE answer=? ORDER BY rowid":"SELECT batch,ordinal,committed,prior,result,child FROM review_members WHERE answer=? ORDER BY rowid DESC");members.text(1,answer);
    while(members.row()){
        const imports::Occurrence id{members.bytes(0),static_cast<std::size_t>(members.integer(1))};impl_->selected_account=account_for_batch(id.batch).identity;
        if(members.integer(2)){
            const auto current=committed_entry(id);
            const ReviewRestore restore{members.integer(3),members.integer(4),members.bytes(5)};
            const auto before=entry_snapshot(id,restore.prior,&current.source);
            std::optional<Money> unchanged;
            if(rules_undo){auto it=rule_balances.find(impl_->selected_account);if(it==rule_balances.end())it=rule_balances.emplace(impl_->selected_account,committed_balance()).first;unchanged=it->second;}
            auto balance=balances.find(impl_->selected_account);
            if(balance==balances.end())balance=balances.emplace(impl_->selected_account,committed_balance()).first;
            write_review_row(answer,next_child(),id,before.draft,{imports::Disposition::include,{}},before.active,true,true,{},unchanged,&balance->second,&current,&restore);
        }else{
            Statement decision(impl_->db,"SELECT decision,duplicate_batch,duplicate_ordinal FROM versions WHERE batch=? AND ordinal=? AND revision=?");decision.text(1,id.batch);decision.integer(2,integer(id.ordinal));decision.integer(3,members.integer(3));if(!decision.row())fail(SQLITE_CORRUPT);
            imports::Decision value{static_cast<imports::Disposition>(decision.integer(0)),{}};if(value.disposition==imports::Disposition::duplicate)value.duplicate_of=imports::Occurrence{decision.bytes(1),static_cast<std::size_t>(decision.integer(2))};
            // Unmerge only changes the duplicate decision. Restore that decision on the current text.
            const auto current_row=root_kind.bytes(0)=="unmerge"?load_row(id,false):app::RowView{};
            const auto& restored_draft=root_kind.bytes(0)=="unmerge"&&current_row.draft?*current_row.draft:review_draft(id,members.integer(3));
            struct Cleanup {bool& flag;bool prior;~Cleanup(){flag=prior;}} cleanup{impl_->cleaning,impl_->cleaning};
            if(root_kind.bytes(0)=="unmerge" && batch(impl_->db,id.batch).state==app::BatchState::committed)impl_->cleaning=true;
            write_review_row(answer,next_child(),id,restored_draft,value,true,true,!editor_undo);
        }
    }
    impl_->cleaning=true;
    // A direct bank-source match owns only the association it created. The
    // source row remains and becomes visible again when that action is undone.
    {Statement matches(impl_->db,"DELETE FROM generated_source_matches AS g WHERE EXISTS(SELECT 1 FROM review_link_history h JOIN ledger_operations l ON l.id=h.operation WHERE h.answer=? AND h.identity=g.link AND g.sequence>h.prior_sequence AND g.sequence<=l.sequence)");matches.text(1,answer);matches.done();}
    {Statement repair(impl_->db,"SELECT batch,ordinal,blocked,result FROM review_repairs WHERE answer=?");repair.text(1,answer);
     if(repair.row()){
        const imports::Occurrence id{repair.bytes(0),static_cast<std::size_t>(repair.integer(1))};const auto state=batch(impl_->db,id.batch);
        Statement latest(impl_->db,"SELECT max(revision) FROM versions WHERE batch=? AND ordinal=?");latest.text(1,id.batch);latest.integer(2,integer(id.ordinal));if(!latest.row() || !review_restores_revision(impl_->db,id,false,latest.integer(0),repair.integer(3)))fail(SQLITE_CONSTRAINT,"Undo later transaction changes first.");
        {Statement inverse(impl_->db,"DELETE FROM review_undo_members WHERE original_child IN(SELECT child FROM review_members WHERE batch=? AND ordinal=?)");inverse.text(1,id.batch);inverse.integer(2,integer(id.ordinal));inverse.done();Statement members(impl_->db,"DELETE FROM review_members WHERE batch=? AND ordinal=?");members.text(1,id.batch);members.integer(2,integer(id.ordinal));members.done();}
        for(const auto* table:{"draft_rule_allocations","draft_rule_fields","draft_allocation_meta","draft_fields","allocations","review_stamps","versions","records"}){
#ifndef ISPENTIT_RULES_STORAGE
            if(std::string_view(table).starts_with("draft_rule"))continue;
#endif
            const auto sql="DELETE FROM "+std::string(table)+" WHERE batch=? AND ordinal=?";Statement remove(impl_->db,sql.c_str());remove.text(1,id.batch);remove.integer(2,integer(id.ordinal));remove.done();
        }
        advance(impl_->db,id.batch,state.revision,"unrepair",static_cast<int>(state.state),static_cast<int>(repair.integer(2)));
     }}
    Statement sources(impl_->db,"SELECT source_batch,source_ordinal,prior_batch,prior_ordinal FROM review_sources WHERE answer=?");sources.text(1,answer);
    while(sources.row()){
        Statement del(impl_->db,"DELETE FROM source_associations WHERE source_batch=? AND source_ordinal=?");del.text(1,sources.bytes(0));del.integer(2,sources.integer(1));del.done();
        Statement add(impl_->db,"INSERT INTO source_associations VALUES(?,?,?,?)");add.text(1,sources.bytes(2));add.integer(2,sources.integer(3));add.text(3,sources.bytes(0));add.integer(4,sources.integer(1));add.done();
    }
    impl_->cleaning=prior_cleaning;
    Statement merged(impl_->db,"DELETE FROM review_merges WHERE answer=?");merged.text(1,answer);merged.done();
    Statement unmerge(impl_->db,"SELECT question,request FROM review_answers WHERE id=?");unmerge.text(1,answer);
    if(!unmerge.row() || unmerge.bytes(0)!="unmerge")return;
    const auto stored_request=unmerge.bytes(1);
    std::string_view request=stored_request;
    auto take=[&](std::string& out){if(request.empty() || request.front()=='\n')fail(SQLITE_CORRUPT,"Unmerge history is incomplete");const auto mark=request.find('\n');if(mark==std::string_view::npos || mark==0 || mark>1000000)fail(SQLITE_CORRUPT,"Unmerge history is incomplete");out.assign(request.substr(0,mark));request.remove_prefix(mark+1);};
    auto number=[&]{std::string text;take(text);std::int64_t value=0;for(const char c:text){if(c<'0'||c>'9'||value>(std::numeric_limits<std::int64_t>::max()- (c-'0'))/10)fail(SQLITE_CORRUPT,"Unmerge history is incomplete");value=value*10+(c-'0');}return value;};
    std::string original,target;take(original);take(target);const auto target_ordinal=number();const auto count=number();
    if(count<1 || count>4096)fail(SQLITE_CORRUPT,"Unmerge history is incomplete");
    for(std::int64_t i=0;i<count;++i){std::string batch;take(batch);const auto ordinal=number();Statement restore(impl_->db,"INSERT INTO review_merges VALUES(?,?,?,?,?)");restore.text(1,batch);restore.integer(2,ordinal);restore.text(3,target);restore.integer(4,target_ordinal);restore.text(5,original);restore.done();}
    if(!request.empty())fail(SQLITE_CORRUPT,"Unmerge history is incomplete");
}

app::ReviewReceipt ImportStore::link_review_group(std::string_view operation,const app::ReviewAnswer& answer,const app::OperationContext& context) {
    identifier(operation);if(operation.size()>64 || answer.action!=app::ReviewAction::link || answer.automatic || answer.selected.size()!=2)fail(SQLITE_MISUSE,"Choose one transfer pair");
    if(const auto prior=review_outcome(operation)){
        Statement saved(impl_->db,"SELECT request FROM review_answers WHERE id=? AND question=?");saved.text(1,std::string(operation)+"-group-1");saved.text(2,"batch-child:"+std::string(operation));
        if(!saved.row() || saved.bytes(0)!=review_request(answer))fail(SQLITE_CONSTRAINT,"Link retry changed its selection");return *prior;
    }
    context.checkpoint("Checking remaining transfer matches");
    const auto sheet=review_sheet();
    if(answer.generation!=sheet.generation)fail(SQLITE_CONSTRAINT,"The transactions changed. Review them again.");
    const auto question=std::find_if(sheet.questions.begin(),sheet.questions.end(),[&](const auto& q){return q.key==answer.question && q.kind==app::ReviewKind::link;});
    if(question==sheet.questions.end() || question->rows.empty() || question->rows.front().identity!=answer.selected.front())fail(SQLITE_CONSTRAINT,"Select one counterpart");
    for(const auto& id:answer.selected)if(std::none_of(question->rows.begin(),question->rows.end(),[&](const auto& r){return r.identity==id;}))fail(SQLITE_CONSTRAINT,"Select one counterpart");
    // Review cards overlap. Their connected component, rather than just the
    // clicked card, includes the other outgoing row in a repeated-payment group.
    std::map<imports::Occurrence,std::set<imports::Occurrence>> peers;
    for(const auto& q:sheet.questions)if(q.kind==app::ReviewKind::link && !q.rows.empty())for(std::size_t i=1;i<q.rows.size();++i){const auto a=q.rows.front().identity,b=q.rows[i].identity;peers[a].insert(b);peers[b].insert(a);}
    std::set<imports::Occurrence> group(answer.selected.begin(),answer.selected.end());
    std::vector<imports::Occurrence> pending(answer.selected);
    while(!pending.empty()){const auto id=pending.back();pending.pop_back();for(const auto& other:peers[id])if(group.insert(other).second)pending.push_back(other);}
    std::set<std::string> source_set;for(const auto& id:group)source_set.insert(id.batch);
    std::vector<std::string> sources(source_set.begin(),source_set.end());
    if(sheet.generation==INT64_MAX)fail(SQLITE_FULL,"Revision capacity exhausted");
    // sqlite3_total_changes does not rewind on rollback. Never retain a Review
    // snapshot built from the intermediate, uncommitted manual Link.
    struct Invalidate {Impl& state;std::int64_t selected;~Invalidate(){state.selected_account=selected;state.sheet_cache.reset();state.sheet_changes=-1;state.ledger_entry_changes=-1;state.link_rows.clear();state.link_edges.clear();state.link_alias_stamp.clear();state.link_occupied.clear();state.reviewed_transfers.reset();state.reviewed_transfer_stamp.clear();state.review_changes=-1;}} invalidate{*impl_,impl_->selected_account};
    Atomic transaction(impl_->db);
    std::string encoded="batch:";
    const auto append=[&](const app::ReviewAnswer& item){const auto request=review_request(item);encoded+=std::to_string(request.size())+":"+request;};
    append(answer);
    context.checkpoint("Linking the selected transfer");
    write_review_answer(std::string(operation)+"-group-1",answer,sheet,operation);
    // Refresh once after the manual link, inside the same transaction. Selected
    // rows cannot be linked again, but their other eligible splits must still
    // count as competitors. Do not infer that a whole split transaction vanished.
    context.checkpoint("Checking remaining transfer matches");
    const auto remaining=review_sheet();
    std::set<imports::Occurrence> excluded(answer.selected.begin(),answer.selected.end());
    // A manual transaction-level choice hides its other suggestions. Preserve
    // competing unused splits as blockers for this automatic pass nonetheless.
    std::map<imports::Occurrence,app::ReviewTransaction> current;
    for(const auto& q:sheet.questions)for(const auto& row:q.rows)current.emplace(row.identity,row);
    std::set<imports::Occurrence> refreshed;
    const auto describe=[&](const imports::Occurrence& id)->const app::ReviewTransaction&{
        auto& row=current.at(id);if(refreshed.insert(id).second){impl_->selected_account=row.account;const auto loaded=load_row(id,false);if(!loaded.draft)fail(SQLITE_CONSTRAINT,"The transactions changed. Review them again.");row.draft=*loaded.draft;}return row;
    };
    const auto relationships=all_transfers();
    for(const auto& id:answer.selected)for(const auto& other:peers[id])if(std::find(answer.selected.begin(),answer.selected.end(),other)==answer.selected.end() && automatic_link_allocations(describe(id),describe(other),relationships,false))excluded.insert(other);
    const auto planned=automatic_review_plan(remaining,sources,false,true,excluded);
    std::vector<app::ReviewAnswer> follow;
    for(const auto& next:planned)if(std::all_of(next.selected.begin(),next.selected.end(),[&](const auto& id){return group.contains(id);}))follow.push_back(next);
    for(std::size_t i=0;i<follow.size();++i){
        context.checkpoint("Linking transfers, "+std::to_string(i+2)+" of "+std::to_string(follow.size()+1));
        write_automatic_review(std::string(operation)+"-group-"+std::to_string(i+2),follow[i],operation);append(follow[i]);
    }
    // Append the complete immutable parent receipt after its child decisions.
    Statement receipt(impl_->db,"INSERT INTO review_answers VALUES(?,(SELECT coalesce(max(sequence),0)+1 FROM review_answers),2,'batch',?,?)");receipt.text(1,operation);receipt.text(2,encoded);receipt.integer(3,sheet.generation);receipt.done();
    Statement stack(impl_->db,"INSERT INTO review_stack VALUES(?,?)");stack.text(1,operation);stack.integer(2,sheet.generation+1);stack.done();impl_->pending_review_action=operation;
    context.checkpoint("Saving linked transfers");finish([&]{context.seal();transaction.commit();});
    return {std::string(operation),follow.size()+1};
}

app::ReviewReceipt ImportStore::merge_review_batch(std::string_view operation,const std::vector<app::ReviewAnswer>& answers,const app::OperationContext& context) {
    return write_review_batch(operation,answers,context);
}

app::ReviewReceipt ImportStore::write_review_batch(std::string_view operation,const std::vector<app::ReviewAnswer>& answers,const app::OperationContext& context) {
    diag::Span span(diag::Code::review_write);
    ScopedStatements statements(impl_->db);
    identifier(operation);if(operation.size()>64)fail(SQLITE_MISUSE);
    if(answers.empty())fail(SQLITE_CONSTRAINT,"Select at least one match group");
    const bool replaying=impl_->redo_operation==operation;
    bool merging=false,linking=false;
    std::string encoded="batch:";
    std::set<std::string> questions;std::set<imports::Occurrence> selected;
    for(const auto& answer:answers){
        context.checkpoint("Checking selected matches");
        if(answer.action==app::ReviewAction::merge){
            if(answer.question=="selected" || answer.automatic)
                fail(SQLITE_CONSTRAINT,"Choose a duplicate match group");
            merging=true;
        }else{
            // Only Redo can supply automatic links from a saved follow-on batch.
            const bool valid=answer.action==app::ReviewAction::link?answer.selected.size()==2:
                answer.action==app::ReviewAction::not_linked || answer.action==app::ReviewAction::accept_missing;
            if(!valid || answer.question=="selected" || (answer.automatic && (!replaying || answer.action!=app::ReviewAction::link)))
                fail(SQLITE_CONSTRAINT,"Choose a valid transfer decision");
            linking=true;
        }
        if(!questions.insert(answer.question).second)fail(SQLITE_CONSTRAINT,"Select each match group only once");
        for(const auto& id:answer.selected)if(!selected.insert(id).second)fail(SQLITE_CONSTRAINT,"Select each transaction only once in a batch");
        const auto request=review_request(answer);encoded+=std::to_string(request.size())+":"+request;
    }
    if(const auto prior=review_outcome(operation)){Statement saved(impl_->db,"SELECT request FROM review_answers WHERE id=?");saved.text(1,operation);if(!saved.row() || saved.bytes(0)!=encoded)fail(SQLITE_CONSTRAINT,"Batch retry changed its selections");return *prior;}
    context.checkpoint("Checking selected matches");
    const auto sheet=review_sheet();if(sheet.generation==INT64_MAX)fail(SQLITE_FULL,"Revision capacity exhausted");
    for(std::size_t i=0;i<answers.size();++i)if(answers[i].generation!=sheet.generation)fail(SQLITE_CONSTRAINT,("Selected match "+std::to_string(i+1)+" is stale. Review the current groups again.").c_str());
    // A rejection covers the origin and every partner shown on that card.
    // Refuse a batch that also links one of those same pairs.
    if(linking)for(const auto& rejected:answers)if(rejected.action==app::ReviewAction::not_linked) {
        const auto q=std::find_if(sheet.questions.begin(),sheet.questions.end(),[&](const auto& value){return value.key==rejected.question;});
        if(q==sheet.questions.end() || q->kind!=app::ReviewKind::link || q->rows.size()<2)fail(SQLITE_CONSTRAINT,"This transfer question changed. Review it again.");
        for(const auto& linked:answers)if(linked.action==app::ReviewAction::link && linked.selected.size()==2) {
            const auto origin=q->rows.front().identity;
            for(std::size_t i=1;i<q->rows.size();++i) {
                const auto partner=q->rows[i].identity;
                if((linked.selected[0]==origin && linked.selected[1]==partner) || (linked.selected[1]==origin && linked.selected[0]==partner))
                    fail(SQLITE_CONSTRAINT,"A pair is marked both Link and Not this transfer. Choose one decision.");
            }
        }
    }
    Atomic transaction(impl_->db);
    Statement receipt(impl_->db,"INSERT INTO review_answers VALUES(?,(SELECT coalesce(max(sequence),0)+1 FROM review_answers),?,'batch',?,?)");receipt.text(1,operation);receipt.integer(2,static_cast<int>(merging?app::ReviewAction::merge:app::ReviewAction::link));receipt.text(3,encoded);receipt.integer(4,sheet.generation);receipt.done();
    for(std::size_t i=0;i<answers.size();++i){
        context.checkpoint(linking?(merging?"Applying Review decisions, ":"Applying transfer decisions, ")+std::to_string(i+1)+" of "+std::to_string(answers.size()):"Merging selected matches");
        try{const auto child=std::string(operation)+"-group-"+std::to_string(i+1);
            if(answers[i].automatic)write_automatic_review(child,answers[i],operation);
            else write_review_answer(child,answers[i],sheet,operation);}
        catch(const storage::ImportError& error){fail(error.code(),("Selected match "+std::to_string(i+1)+": "+error.what()).c_str());}
    }
    Statement stack(impl_->db,"INSERT INTO review_stack VALUES(?,?)");stack.text(1,operation);stack.integer(2,sheet.generation+1);stack.done();impl_->pending_review_action=operation;
    context.checkpoint(merging && linking?"Saving Review decisions":linking?"Saving transfer decisions":"Validating merged matches");
    finish([&]{context.seal();transaction.commit();});
    return {std::string(operation),static_cast<std::size_t>(std::count_if(answers.begin(),answers.end(),[](const auto& answer){return answer.action==app::ReviewAction::link;}))};
}

// Category assignment uses the same durable relationship snapshots and mutation
// barrier as Review Link. Child transfers never commit outside this transaction.
bool ImportStore::can_undo_transfer_assignment() const {
    Statement top(impl_->db,"SELECT a.id,a.question FROM review_stack s JOIN review_answers a ON a.id=s.answer ORDER BY a.sequence DESC LIMIT 1");
    return top.row() && top.bytes(1)=="transfer-assignment" && action_head() && action_head()->kind==app::ActionKind::review && action_head()->id==top.bytes(0);
}
app::ReviewReceipt ImportStore::assign_categories(std::string_view operation,const app::CategorySelection& selection,const app::OperationContext& context) {
    identifier(operation);
    if(selection.account!=impl_->selected_account || selection.selected.empty())
        fail(SQLITE_CONSTRAINT,"Select at least one transaction in this account");
    // Compare retries with the saved command, without rereading now-changed rows.
    if(const auto receipt=review_outcome(operation)) {
        Statement saved(impl_->db,"SELECT request FROM review_answers WHERE id=? AND question='transfer-assignment'");saved.text(1,operation);
        if(!saved.row())fail(SQLITE_CONSTRAINT,"Operation identity belongs to another command");
        const auto bytes=saved.bytes(0);constexpr std::string_view prefix="transfer-assignment:";
        if(!bytes.starts_with(prefix))fail(SQLITE_CORRUPT);
        transfer_codec::Reader in{std::string_view(bytes).substr(prefix.size())};
        for(const auto& target:selection.selected) {
            const auto request=transfer_codec::request(in.text());
            const auto owner=account_for_batch(target.identity.batch).identity;
            if(request.mode!=0 || !request.left || request.left->endpoint.account!=owner || request.left->endpoint.entry!=target.identity || request.allocation!=target.allocation || request.category_id!=selection.category || request.category_generation!=selection.generation)
                fail(SQLITE_CONSTRAINT,"Category assignment retry changed its selections");
        }
        if(!in.bytes.empty())fail(SQLITE_CONSTRAINT,"Category assignment retry changed its selections");
        return *receipt;
    }
    if(selection.generation!=ledger_edit_generation())fail(SQLITE_CONSTRAINT,"Transactions changed; select them again");
    std::string category_path;
    if(!selection.category.empty()){const auto category=resolve_category(selection.category);if(!category.assignable)fail(SQLITE_CONSTRAINT,"Choose an available category");category_path=category.path;}
    const auto links=all_transfers();std::vector<app::TransferRequest> requests;std::size_t serial=0;
    const auto open_account=impl_->selected_account;
    struct OpenAccount {Impl& state;std::int64_t account;~OpenAccount(){state.selected_account=account;}} open{*impl_,open_account};
    for(const auto& target:selection.selected) {
        context.checkpoint("Reading selected transactions");
        if(target.identity.batch.starts_with("~transfer-"))fail(SQLITE_CONSTRAINT,"Nothing was changed. This entry was created for the transfer. Change the category on the original transaction in the other account, and this entry will be removed.");
        const auto owner=account_for_batch(target.identity.batch).identity;
        impl_->selected_account=owner;require_account(target.identity.batch);
        const auto info=batch(impl_->db,target.identity.batch);const bool accepted=transaction_accepted(target.identity);
        const auto row=load_row(target.identity,false);if(!row.draft || row.excluded_by_clear)fail(SQLITE_CONSTRAINT,"Transaction is unavailable");
        const auto draft=accepted?committed_entry(target.identity).current.draft:*row.draft;
        const auto& allocations=draft.transaction.allocations();
        if(target.allocation.empty() && allocations.size()!=1)fail(SQLITE_CONSTRAINT,"Choose which split to change");
        const auto allocation=std::find_if(allocations.begin(),allocations.end(),[&](const auto& a){return target.allocation.empty() || a.identity==target.allocation;});
        if(allocation==allocations.end())fail(SQLITE_CONSTRAINT,"Choose which split to change");
        const bool imported=!info.manual;
        app::TransferRequest request{};request.action=app::TransferAction::retarget;request.mode=0;
        request.link=std::string(operation)+"-"+std::to_string(++serial);request.kept=request.link+"-kept";
        request.left=transfers::AllocationFact{{owner,target.identity,allocation->identity},allocation->amount,draft.date,accepted?transfers::State::committed:transfers::State::draft,imported,false,!imported,!imported};
        for(const auto& value:links)if(!value.link.unresolved)for(const auto* side:{&value.link.origin,&value.link.destination})if(side->state!=transfers::State::removed && side->endpoint==request.left->endpoint){request.link=value.link.identity;request.left=fact_from(*side);}
        request.expected_sequence=transfer_sequence();request.batch_revision=info.revision;
        request.allocation=target.allocation;request.category_generation=selection.generation;request.category_id=selection.category;request.category_path=category_path;
        requests.push_back(std::move(request));
    }
    return assign_transfer_batch(operation,requests,context);
}

app::ReviewReceipt ImportStore::assign_transfer_batch(std::string_view operation,const std::vector<app::TransferRequest>& requests,const app::OperationContext& context) {
    ScopedStatements statements(impl_->db);
    identifier(operation);if(operation.size()>64)fail(SQLITE_MISUSE);
    if(requests.empty())fail(SQLITE_CONSTRAINT,"Select at least one transaction");
    std::string encoded="transfer-assignment:";
    std::set<imports::Occurrence> entries;
    std::set<std::string> link_ids;
    const auto sequence=requests.front().expected_sequence;
    const bool categories=requests.front().mode==0;
    const auto open_account=impl_->selected_account;
    struct OpenAccount {Impl& state;std::int64_t account;~OpenAccount(){state.selected_account=account;}} open{*impl_,open_account};
    for(const auto& request:requests){
        context.checkpoint("Checking transfer assignments");
        if(request.action!=app::TransferAction::retarget || (request.mode!=0 && request.mode!=1) || !request.left || (request.mode==1 && !request.generated) || request.mode!=requests.front().mode || request.expected_sequence!=sequence)
            fail(SQLITE_CONSTRAINT,"Invalid transfer assignment batch");
        // Each row names its own account. The open account is not the source list.
        if(account_for_batch(request.left->endpoint.entry.batch).identity!=request.left->endpoint.account)fail(SQLITE_CONSTRAINT,"Invalid transfer assignment batch");
        if(!categories && request.generated->account==request.left->endpoint.account)fail(SQLITE_CONSTRAINT,"One selected transaction is already in the destination account. Nothing was changed.");
        if(!categories && request.generated_currency!=request.left->amount.currency().definition_id())fail(SQLITE_CONSTRAINT,"These accounts use different currencies. Nothing was changed.");
        if(!entries.insert(request.left->endpoint.entry).second || !link_ids.insert(request.link).second)fail(SQLITE_CONSTRAINT,"Select each transaction and relationship only once");
        const auto bytes=transfer_codec::encode(request);encoded+=std::to_string(bytes.size())+":"+bytes;
    }
    const auto request_hash=session_snapshot::digest(encoded);
    session_snapshot::retry(impl_->db,operation,"transfer-assignment",request_hash);
    if(const auto prior=review_outcome(operation)){
        Statement saved(impl_->db,"SELECT request FROM review_answers WHERE id=? AND question='transfer-assignment'");saved.text(1,operation);
        if(!saved.row() || saved.bytes(0)!=encoded)fail(SQLITE_CONSTRAINT,"Transfer assignment retry changed its selections");
        return *prior;
    }
    const auto generation=review_generation(impl_->db);if(generation==INT64_MAX)fail(SQLITE_FULL,"Revision capacity exhausted");
    for(const auto& request:requests)if(request.category_generation>=0 && request.category_generation!=generation)fail(SQLITE_CONSTRAINT,"Transactions changed; select them again");
    Atomic transaction(impl_->db);
    // Validate every caller snapshot before any sibling advances a batch revision.
    const auto initial=all_transfers();
    const auto linked=[&](const app::TransferRequest& request){return std::any_of(initial.begin(),initial.end(),[&](const auto& v){return !v.link.unresolved && v.link.origin.state!=transfers::State::removed && (v.link.origin.endpoint==request.left->endpoint || v.link.destination.endpoint==request.left->endpoint);});};
    const auto category_draft=[&](const app::TransferRequest& request){
        const auto& fact=*request.left;const auto id=fact.endpoint.entry;
        const auto owner=account_for_batch(id.batch).identity;
        if(request.expected_sequence!=sequence || sequence!=transfer_sequence() || batch(impl_->db,id.batch).revision!=request.batch_revision || owner!=fact.endpoint.account)
            fail(SQLITE_CONSTRAINT,"Transaction changed; refresh before changing category");
        impl_->selected_account=owner;require_writable_account(impl_->db,impl_->selected_account);require_management_shape(request);
        const bool committed=transaction_accepted(id);
        if(committed!=(fact.state==transfers::State::committed) || fact.generated)fail(SQLITE_CONSTRAINT,"Invalid category assignment");
        auto row=load_row(id,false);if(!row.draft || row.excluded_by_clear || row.matched_generated || (row.decision.disposition!=imports::Disposition::include && row.decision.disposition!=imports::Disposition::unresolved))fail(SQLITE_CONSTRAINT,"Resolve the transaction before changing category");
        auto draft=committed?committed_entry(id).current.draft:*row.draft;
        if(committed && !committed_entry(id).current.active)fail(SQLITE_CONSTRAINT,"Transaction was removed");
        // Manual ledger entries have no imported original. Validate the supplied
        // kind against the stored transaction rather than requiring import evidence.
        const bool imported=!batch(impl_->db,id.batch).manual;
        if(fact.imported!=imported || fact.manually_entered==imported)
            fail(SQLITE_CONSTRAINT,"Transaction changed; refresh before changing category");
        const auto previous=draft;auto aa=draft.transaction.allocations();auto a=std::find_if(aa.begin(),aa.end(),[&](const auto& value){return value.identity==fact.endpoint.allocation;});
        if(a==aa.end() || a->amount!=fact.amount || draft.date!=fact.date)fail(SQLITE_CONSTRAINT,"Transaction changed; refresh before changing category");
        if(!request.category_id.empty()){const auto display=resolve_category(request.category_id);if(!display.assignable || display.path!=request.category_path)fail(SQLITE_CONSTRAINT,"Choose an available category");}
        else if(!request.category_path.empty())fail(SQLITE_CONSTRAINT,"Choose an ordinary category or Uncategorized");
        a->category=request.category_path;a->category_binding=request.category_id.empty()?std::optional<CategoryBinding>{}:CategoryBinding{request.category_id,catalog_sequence(impl_->db)};a->category_owner=FieldOwnership::manual;a->category_rule.reset();
        draft.transaction=draft.transaction.corrected(draft.transaction.effective_total(),std::move(aa));return canonical_draft(id,draft,previous,committed?committed_entry(id).current.revision+1:request.batch_revision+1,committed);
    };
    std::vector<std::optional<imports::DraftRow>> ordinary;
    for(const auto& request:requests){context.checkpoint("Checking transfer assignments");
        if(request.left)impl_->selected_account=request.left->endpoint.account;
        if(request.mode==0 && !linked(request))ordinary.push_back(category_draft(request));
        else {(void)preview_transfer(request);ordinary.push_back({});}
    }
    const RetainedRowReads retained{sqlite3_total_changes64(impl_->db),std::move(entries)};
    Statement receipt(impl_->db,"INSERT INTO review_answers VALUES(?,(SELECT coalesce(max(sequence),0)+1 FROM review_answers),2,'transfer-assignment',?,?)");
    receipt.text(1,operation);receipt.text(2,encoded);receipt.integer(3,generation);receipt.done();
    struct Scope {Impl& state;~Scope(){state.composing_review=false;}} scope{*impl_};
    std::size_t serial=0;std::set<std::string> changed;
    for(auto request:requests){
        context.checkpoint("Assigning transfers");
        const auto before=all_transfers();const auto child=std::string(operation)+"-transfer-"+std::to_string(++serial);
        if(request.left)impl_->selected_account=request.left->endpoint.account;
        const auto id=request.left->endpoint.entry;
        const bool record_category=request.mode==0 && (request.left->imported || request.left->ledger_entry);
        const bool committed=record_category && transaction_accepted(id);
        std::int64_t prior=0;
        if(record_category){if(committed)prior=committed_entry(id).current.revision;else{Statement v(impl_->db,"SELECT max(revision) FROM versions WHERE batch=? AND ordinal=?");v.text(1,id.batch);v.integer(2,integer(id.ordinal));if(!v.row() || v.null(0))fail(SQLITE_CORRUPT);prior=v.integer(0);}}
        request.expected_sequence=transfer_sequence();
        if(request.left->imported || request.left->ledger_entry)request.batch_revision=batch(impl_->db,id.batch).revision;
        impl_->composing_review=true;
        if(ordinary[serial-1]){
            write_review_row(operation,child,id,*ordinary[serial-1],load_row(id,false).decision,true,false,false);
        }else apply_transfer(child,request);
        impl_->composing_review=false;
        if(record_category && !ordinary[serial-1]){
            std::int64_t result=0;if(committed)result=committed_entry(id).current.revision;else{Statement v(impl_->db,"SELECT max(revision) FROM versions WHERE batch=? AND ordinal=?");v.text(1,id.batch);v.integer(2,integer(id.ordinal));if(!v.row() || v.null(0))fail(SQLITE_CORRUPT);result=v.integer(0);}
            Statement member(impl_->db,"INSERT INTO review_members VALUES(?,?,?,?,?,?,?)");member.text(1,operation);member.text(2,id.batch);member.integer(3,integer(id.ordinal));member.integer(4,committed?1:0);member.integer(5,prior);member.integer(6,result);member.text(7,child);member.done();
        }
        for(const auto& value:all_transfers()){
            const auto old=std::find_if(before.begin(),before.end(),[&](const auto& v){return v.link.identity==value.link.identity;});const auto payload=transfer_codec::encode(value);
            if(old!=before.end() && payload==transfer_codec::encode(*old))continue;
            if(!changed.insert(value.link.identity).second)fail(SQLITE_CONSTRAINT,"Selected transfers affect the same relationship");
            Statement history(impl_->db,"INSERT INTO review_link_history VALUES(?,?,?,?,?,?)");history.text(1,operation);history.text(2,value.link.identity);
            if(old!=before.end())history.blob(3,transfer_codec::encode(*old));
            history.blob(4,payload);history.text(5,child);history.integer(6,old==before.end()?0:old->sequence);history.done();
        }
    }
    Statement stack(impl_->db,"INSERT INTO review_stack VALUES(?,?)");stack.text(1,operation);stack.integer(2,generation+1);stack.done();impl_->pending_review_action=operation;
    session_snapshot::completed(impl_->db,operation,"transfer-assignment",request_hash);
    context.checkpoint("Validating transfer assignments");
    // Only ordinary category writes are confined to the selected rows. Even
    // one transfer in the batch can change an unselected counterpart.
    const bool ordinary_only=changed.empty() && std::all_of(ordinary.begin(),ordinary.end(),
        [](const auto& draft){return draft.has_value();});
    app::ReviewReceipt result{std::string(operation)};
    result.ledger_update=finish([&]{context.seal();transaction.commit();},false,false,ordinary_only?&retained:nullptr);
    if(ordinary_only)retain_review_ledger_entries(*impl_,retained.epoch,retained.changed);
    return result;
}

// The existing snapshot journal also records editor acceptances. No pending
// buffer is persisted: only a complete, validated transaction reaches this API.
app::ReviewReceipt ImportStore::edit_transaction(std::string_view operation,const imports::Occurrence& id,std::int64_t revision,const std::optional<app::EntryToken>& token,const imports::DraftRow& input) {
    return edit_transaction_impl(operation,id,revision,token,input,nullptr);
}
app::ReviewReceipt ImportStore::edit_manual_transfer(std::string_view operation,const imports::Occurrence& id,
    std::int64_t revision,const imports::DraftRow& input,const app::ManualTransferEdit& transfer) {
    return edit_transaction_impl(operation,id,revision,{},input,&transfer);
}
app::ReviewReceipt ImportStore::edit_transaction_impl(std::string_view operation,const imports::Occurrence& id,std::int64_t revision,
    const std::optional<app::EntryToken>& token,const imports::DraftRow& input,const app::ManualTransferEdit* transfer) {
    identifier(operation);if(operation.size()>64)fail(SQLITE_MISUSE);
    transfer_codec::Writer request;request.text(review_key(id));request.number(revision);request.number(token?1:0);
    if(token){request.text(review_key(token->identity));request.number(token->revision);request.number(integer(token->dependencies.size()));for(const auto& dependency:token->dependencies){request.text(dependency.batch);request.number(dependency.revision);request.number(static_cast<int>(dependency.state));}}
    if(transfer){
        request.text("manual-transfer");
        request.number(transfer->confirmed_generation.value_or(-1));
        for(const auto& [position,account]:transfer->destinations){request.number(integer(position));request.number(account);}
    }
    const auto encoded=request.bytes;
    session_snapshot::request_draft(request,input);const auto request_hash=session_snapshot::digest(request.bytes);
    session_snapshot::retry(impl_->db,operation,"editor",request_hash);
    if(const auto outcome=ActionChain(impl_->db).durable_outcome(operation,request_hash);outcome && *outcome==ActionChain::Outcome::no_change)return {std::string(operation)};
    require_account(id.batch);require_writable_account(impl_->db,impl_->selected_account);
    if(const auto receipt=review_outcome(operation)){
        Statement saved(impl_->db,"SELECT a.request,m.committed,m.prior,m.result FROM review_answers a JOIN review_members m ON m.answer=a.id WHERE a.id=? AND a.question='ledger-edit' AND m.batch=? AND m.ordinal=?");
        saved.text(1,operation);saved.text(2,id.batch);saved.integer(3,integer(id.ordinal));
        if(!saved.row() || saved.bytes(0)!=encoded)fail(SQLITE_CONSTRAINT,"Edit retry changed its transaction");
        const bool accepted=saved.integer(1)!=0;
        Statement link(impl_->db,"SELECT 1 FROM review_link_history WHERE answer=? LIMIT 1");link.text(1,operation);
        const bool draft_transfer=!accepted && link.row();
        const auto before=accepted?entry_snapshot(id,saved.integer(2)).draft:review_draft(id,saved.integer(2),draft_transfer);
        const auto after=accepted?entry_snapshot(id,saved.integer(3)).draft:review_draft(id,saved.integer(3),draft_transfer);
        if(!same_draft(draft_transfer && !transfer?input:canonical_draft(id,input,before,saved.integer(3),accepted,false),after))fail(SQLITE_CONSTRAINT,"Edit retry changed its values");
        return *receipt;
    }
    if(review_survivor(impl_->db,id)!=id)fail(SQLITE_CONSTRAINT,"Edit the retained transaction");
    const auto info=batch(impl_->db,id.batch);if(info.revision!=revision)fail(SQLITE_CONSTRAINT,"Transaction changed; refresh before editing");
    const auto row=load_row(id,false);
    if(!row.draft || row.excluded_by_clear || row.matched_generated)fail(SQLITE_CONSTRAINT,"Resolve this record before editing");
    const bool committed=transaction_accepted(id);
    if(committed!=token.has_value())fail(SQLITE_CONSTRAINT,"Transaction acceptance changed; refresh before editing");
    const auto generation=review_generation(impl_->db);if(generation==INT64_MAX)fail(SQLITE_FULL);
    auto canonical=*row.draft;auto original=canonical;
    std::optional<EntryLinkPlan> links;
    const auto before_links=all_transfers();
    std::optional<std::int64_t> retained_ruleset;
    bool draft_transfer=false;
    if(committed){
        const auto current=committed_entry(id);if(current.token!=*token)fail(SQLITE_CONSTRAINT,"Transaction changed; refresh before editing");
        const auto preview=preview_committed_change({app::ChangeKind::correct,id,input,{}});
        original=current.current.draft;canonical=preview.after_entry.draft;
        links=plan_entry_links(before_links,id,current.current.draft,canonical,false);
    }else{
        if(info.state!=app::BatchState::pending && info.state!=app::BatchState::protected_drafts &&
           !restored_draft(impl_->db,id))fail(SQLITE_CONSTRAINT,"This draft is not editable");
        if(info.revision==INT64_MAX)fail(SQLITE_FULL);
        if(transfer){
            if(!info.manual)fail(SQLITE_CONSTRAINT,"Choose a New manually entered transaction.");
            if(transfer->confirmed_generation && *transfer->confirmed_generation!=generation)
                fail(SQLITE_CONSTRAINT,"The transfer changed. Review the edit again before saving.");
            canonical=canonical_draft(id,input,row.draft,info.revision+1,false);
            for(const auto& [position,destination]:transfer->destinations){
                const auto& allocations=canonical.transaction.allocations();
                if(position>=allocations.size() || destination<0)fail(SQLITE_CONSTRAINT,"Choose a transfer split again.");
                if(destination==0)continue;
                if(destination==impl_->selected_account ||
                   !allocations[position].category.empty() || allocations[position].category_binding)
                    fail(SQLITE_CONSTRAINT,"Choose a different account for this transfer.");
                require_writable_account(impl_->db,destination);
                if(account_by_id(destination).currency!=allocations[position].amount.currency())
                    fail(SQLITE_CONSTRAINT,"This account uses another currency. Select both transactions and choose Link.");
            }
            const auto sequence=financial_sequence(impl_->db);
            if(sequence==INT64_MAX)fail(SQLITE_FULL,"History capacity exhausted");
            auto plan=plan_manual_transfer_edit(transfers(),impl_->selected_account,id,original,canonical,
                transfer->destinations,operation,sequence+1);
            for(const auto& changed:plan.changed){
                const auto& destination=changed.link.destination;
                if(destination.state==transfers::State::draft && local_side(destination))
                    require_writable_account(impl_->db,destination.endpoint.account);
            }
            imports::validate_draft(row.source,canonical,row.source.source_currency && *row.source.source_currency!=canonical.transaction.effective_total().currency());
            if(plan.breaks_link && !transfer->confirmed_generation){
                std::string message="Saving will break the affected transfer links.";
                if(plan.keeps_counterpart)message+=" Independent or accepted postings stay in their accounts.";
                if(plan.removes_generated)message+=" iSpentIt removes the affected New generated entries.";
                if(plan.drops_proposal)message+=" iSpentIt releases the proposed bank match and keeps the imported transaction.";
                if(plan.creates_counterpart)message+=" iSpentIt creates entries in the newly chosen accounts.";
                return {{},0,std::move(message),generation};
            }
            draft_transfer=true;
            links.emplace();links->changed=std::move(plan.changed);
        }else if(transfer_linked(id)){
            canonical.date=input.date;
            if(!same_draft(canonical,input))fail(SQLITE_CONSTRAINT,"Only the date can be changed on this New transfer.");
            auto changed=plan_draft_transfer_date(transfers(),impl_->selected_account,id,original.date,canonical.date);
            if(changed.empty())fail(SQLITE_CONSTRAINT,"This transfer date is locked.");
            draft_transfer=true;
            if(original.date!=canonical.date){links.emplace();links->changed=std::move(changed);}
        }else canonical=canonical_draft(id,input,row.draft,info.revision+1,false);
#ifdef ISPENTIT_RULES_STORAGE
        if(draft_transfer){
            Statement mark(impl_->db,R"SQL(SELECT ruleset_revision FROM draft_rule_fields
                WHERE batch=?1 AND ordinal=?2 AND revision=(SELECT max(revision) FROM versions WHERE batch=?1 AND ordinal=?2))SQL");
            mark.text(1,id.batch);mark.integer(2,integer(id.ordinal));if(mark.row())retained_ruleset=mark.integer(0);
        }
#endif
        imports::validate_draft(row.source,canonical,row.source.source_currency && *row.source.source_currency!=canonical.transaction.effective_total().currency());
    }
    // Import readiness uses retained source evidence, inclusion, dates, money
    // and transfer allocations. The editor can pin a balancing split while
    // saving text, without changing any of those inputs.
    auto readiness_image=canonical;
    readiness_image.payee=original.payee;
    readiness_image.payee_owner=original.payee_owner;
    readiness_image.payee_rule=original.payee_rule;
    readiness_image.memo=original.memo;
    readiness_image.memo_owner=original.memo_owner;
    readiness_image.memo_rule=original.memo_rule;
    readiness_image.remainder_allocation=original.remainder_allocation;
    readiness_image.manual_split_amounts=original.manual_split_amounts;
    const auto cache_changes=sqlite3_total_changes64(impl_->db);
    const bool single_text=!committed && original.transaction.allocations().size()==1 &&
        (original.memo!=canonical.memo || original.payee!=canonical.payee ||
         original.payee_owner!=canonical.payee_owner || original.payee_rule!=canonical.payee_rule);
    const bool keep_readiness=!single_text && !transfer && impl_->review_changes==cache_changes &&
        same_draft(original,readiness_image) && (!links || links->changed.empty());
    const bool keep_sheet=[&]{
        // An accepted memo edit can change a card's row image. It can also
        // affect link exclusions or the validity of a dependent duplicate.
        if(!keep_readiness || !committed || row.decision.disposition!=imports::Disposition::include ||
           original.payee!=canonical.payee || original.payee_owner!=canonical.payee_owner ||
           !impl_->sheet_cache || impl_->sheet_changes!=cache_changes)return false;
        if(original.memo!=canonical.memo) {
            const auto exclusions=link_exclusions();
            if(std::any_of(exclusions.begin(),exclusions.end(),[&](const auto& rule){
                return !rule.removed && rule.field=="memo" && (!rule.account || rule.account==impl_->selected_account);
            }))return false;
        }
        Statement dependent(impl_->db,"SELECT 1 FROM versions WHERE duplicate_batch=? AND duplicate_ordinal=? LIMIT 1");
        dependent.text(1,id.batch);dependent.integer(2,integer(id.ordinal));
        return !dependent.row();
    }();
    Atomic transaction(impl_->db);
    if(same_draft(original,canonical) && (!links || links->changed.empty())){
        ActionChain(impl_->db).no_change(action_token(),operation,request_hash);
        session_snapshot::completed(impl_->db,operation,"editor",request_hash);
        transaction.commit();return {std::string(operation)};
    }
    Statement receipt(impl_->db,"INSERT INTO review_answers VALUES(?,(SELECT coalesce(max(sequence),0)+1 FROM review_answers),2,'ledger-edit',?,?)");
    receipt.text(1,operation);receipt.text(2,encoded);receipt.integer(3,generation);receipt.done();
    const auto child=std::string(operation)+"-edit";
    write_review_row(operation,child,id,canonical,row.decision,true,false,false,retained_ruleset);
    if(draft_transfer && !impl_->redo_operation.empty())retain_redo_image(impl_->db,id,info.revision+1,false,canonical);
    if(links && !links->changed.empty()){
        if(draft_transfer){
            const auto sequence=financial_sequence(impl_->db);
            if(sequence==INT64_MAX)fail(SQLITE_FULL,"History capacity exhausted");
            const auto balance=committed_balance();
            append_financial(impl_->db,child,app::ChangeKind::transfer,{"",0},-1,0,balance,Money(0,balance.currency()),balance,"",sequence,catalog_sequence(impl_->db));
        }
        if(transfer)write_entry_links(child,impl_->selected_account,app::TransferAction::relink,financial_sequence(impl_->db),links->changed,id,transfer->destinations);
        else write_entry_links(child,impl_->selected_account,app::TransferAction::relink,financial_sequence(impl_->db),links->changed);
        for(const auto& value:links->changed){
            const auto old=std::find_if(before_links.begin(),before_links.end(),[&](const auto& v){return v.link.identity==value.link.identity;});
            Statement history(impl_->db,"INSERT INTO review_link_history VALUES(?,?,?,?,?,?)");history.text(1,operation);history.text(2,value.link.identity);
            if(old!=before_links.end())history.blob(3,transfer_codec::encode(*old));
            history.blob(4,transfer_codec::encode(value));history.text(5,child);history.integer(6,old==before_links.end()?0:old->sequence);history.done();
        }
    }
    Statement stack(impl_->db,"INSERT INTO review_stack VALUES(?,?)");stack.text(1,operation);stack.integer(2,generation+1);stack.done();impl_->pending_review_action=operation;
    session_snapshot::completed(impl_->db,operation,"editor",request_hash);
    const RetainedRowReads retained{cache_changes,{id}};
    app::ReviewReceipt result{std::string(operation)};
    result.ledger_update=finish([&]{transaction.commit();},false,keep_readiness,(!links || links->changed.empty())?&retained:nullptr);
    if(keep_readiness) {
        const auto now=sqlite3_total_changes64(impl_->db);
        if(!committed) {
            const auto batch=impl_->reviews.find(id.batch);
            if(batch!=impl_->reviews.end()) {
                batch->second.revision=info.revision+1;
                const auto row=batch->second.rows.find(id.ordinal);
                if(row!=batch->second.rows.end())row->second.row.draft=canonical;
            }
        }
        impl_->review_changes=now;
        for(auto& [key,epoch]:impl_->read_epochs)if(key!=id && epoch==cache_changes)epoch=now;
    }
    if(keep_sheet && sqlite3_get_autocommit(impl_->db) && impl_->sheet_cache && impl_->sheet_changes==cache_changes) {
        auto& sheet=*impl_->sheet_cache;
        for(auto& question:sheet.questions)for(auto& item:question.rows)
            if(item.identity==id)item.draft=canonical;
        sheet.generation=review_generation(impl_->db);
        sheet.can_undo=false; // The editor owns the newest Undo action.
        impl_->sheet_changes=sqlite3_total_changes64(impl_->db);
    }
    if(!links || links->changed.empty())retain_review_ledger_entries(*impl_,cache_changes,{id});
    return result;
}
bool ImportStore::can_undo_transaction_edit(std::string_view edit) const {
    Statement top(impl_->db,"SELECT s.answer,s.generation,a.question FROM review_stack s JOIN review_answers a ON a.id=s.answer ORDER BY a.sequence DESC LIMIT 1");
    return top.row() && top.bytes(0)==edit && (top.bytes(2)=="ledger-edit" || top.bytes(2)=="ledger-edit-batch" || top.bytes(2)=="ledger-delete") && action_head() && action_head()->id==edit;
}
app::ReviewReceipt ImportStore::undo_transaction_edit(std::string_view operation,std::string_view edit) {
    if(const auto receipt=review_outcome(operation)){
        Statement prior(impl_->db,"SELECT answer FROM review_undos WHERE id=?");prior.text(1,operation);
        if(!prior.row() || prior.bytes(0)!=edit)fail(SQLITE_CONSTRAINT,"Undo retry changed its edit");
        return *receipt;
    }
    if(!can_undo_transaction_edit(edit))fail(SQLITE_CONSTRAINT,"Later changes prevent transaction edit Undo");
    return undo_review(operation);
}
