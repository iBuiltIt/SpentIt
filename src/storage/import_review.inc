// Session review state belongs to the exclusively locked connection. Mutations
// publish it before their durable boundary; the rollback hook drops speculative
// results. It is reconstructed after verified open, never persisted as authority.
std::optional<app::LedgerDraftUpdate> ImportStore::finish(const std::function<void()>& commit,bool compatible,bool import_state_unchanged,
                                                        const RetainedRowReads* retained,const RetainedRowReads* duplicate) {
    if(impl_->composing_rule_save || impl_->composing_review){commit();return {};}
    std::optional<app::LedgerDraftUpdate> update;
    if(!impl_->cancelling_import.empty()) {
        ActionChain(impl_->db).finish_import(impl_->cancelling_import,true);
    } else if(!impl_->import_action.empty()) {
        const auto preparing=ActionChain(impl_->db).preparing();
        const auto head=action_head();
        if(preparing ? preparing->id!=impl_->import_action : (!head || head->id!=impl_->import_action))
            fail(SQLITE_CONSTRAINT,"Import workflow changed before saving");
    } else if(impl_->undo_token) {
        if(!impl_->legacy_undo_domain.empty())session_snapshot::completed(impl_->db,impl_->undo_operation,impl_->legacy_undo_domain,impl_->legacy_undo_digest);
        if(!impl_->undo_target.empty())ActionChain(impl_->db).detached(impl_->undo_target,impl_->undo_operation,impl_->undo_digest);
        else ActionChain(impl_->db).reversed(*impl_->undo_token,impl_->undo_operation,impl_->undo_digest);
    } else if(!impl_->pending_review_action.empty()) {
        publish_review_action(impl_->pending_review_action);
        impl_->pending_review_action.clear();
    } else if(impl_->pending_action) {
        ActionChain(impl_->db).applied(action_token(),*impl_->pending_action,impl_->pending_action_digest);
        impl_->pending_action.reset();impl_->pending_action_digest.clear();
    } else {
        if(!compatible)fail(SQLITE_MISUSE,"Saved command has no Undo classification");
        ActionChain(impl_->db).compatible_change(action_token());
    }
    if(!import_state_unchanged) {
        const auto before_cleanup=sqlite3_total_changes64(impl_->db);
        exec(impl_->db,"DELETE FROM source_associations WHERE source_batch IN(SELECT id FROM batches WHERE state=2) OR (source_batch IN(SELECT id FROM batches WHERE state=4) AND NOT EXISTS(SELECT 1 FROM retained_transfer_rows r WHERE r.batch=source_batch AND r.ordinal=source_ordinal))");
        bool rule_linked=false;
        for(const auto& value:all_transfers())for(const auto* side:{&value.link.origin,&value.link.destination}){
            if(retained && retained->account_rules && (retained->changed.contains(side->endpoint.entry) ||
                (side->attached_evidence && retained->changed.contains(side->attached_evidence->endpoint.entry)) ||
                (side->proposed_evidence && retained->changed.contains(side->proposed_evidence->endpoint.entry))))rule_linked=true;
            Statement active(impl_->db,"UPDATE generated_source_matches SET active=? WHERE link=? AND account=? AND active!=?");const auto live=side->state!=transfers::State::removed?1:0;active.integer(1,live);active.text(2,value.link.identity);active.integer(3,side->endpoint.account);active.integer(4,live);active.done();
        }
        // These edits name every changed row and do not change source
        // associations or relationships. Promote only exact pre-write reads;
        // dependent duplicate decisions and any actual cleanup force re-reading.
        const auto now=sqlite3_total_changes64(impl_->db);
        if(retained && now==before_cleanup)for(auto& [id,epoch]:impl_->read_epochs) {
            const auto row=impl_->read_rows.rows.find(id);
            if(epoch==retained->epoch && !retained->changed.contains(id) && row!=impl_->read_rows.rows.end() &&
               (!row->second.decision.duplicate_of || !retained->changed.contains(*row->second.decision.duplicate_of)))epoch=now;
        }
        const bool refreshed=retained && now==before_cleanup && !rule_linked && refresh_draft_readiness(*retained,update);
        // Duplicate answers can move source associations. Do not promote any
        // individual row reads across that write, even for unrelated groups.
        const bool reuse_groups=duplicate && now==before_cleanup && duplicate->epoch==impl_->review_changes &&
            !impl_->verifying && !impl_->publishing_review && !impl_->preparing_review && impl_->redo_operation.empty() &&
            !impl_->undo_joined && !impl_->legacy_undo_finalize;
        if(!refreshed)prepare_review(false,reuse_groups?&duplicate->changed:nullptr);
        const auto prepared_changes=sqlite3_total_changes64(impl_->db);
        exec(impl_->db,"DELETE FROM import_completions");
        for(const auto& [id,review]:impl_->reviews)if(review.included==0 && review.warning.empty()) {
            Statement complete(impl_->db,"INSERT INTO import_completions SELECT id FROM batches WHERE id=? AND state=0 AND blocked=0 AND NOT EXISTS(SELECT 1 FROM import_group_accounts m WHERE m.batch=batches.id AND m.created=1)");complete.text(1,id);complete.done();
        }
        impl_->review_changes=sqlite3_total_changes64(impl_->db);
        for(auto& [id,epoch]:impl_->read_epochs){(void)id;if(epoch==prepared_changes)epoch=impl_->review_changes;}
        if(refreshed)retain_draft_sheet(*retained);
    }
    if(!impl_->redo_operation.empty())verify();
    if(impl_->observer && !impl_->undo_joined)impl_->observer(ImportPhase::before_commit);
    commit();
    if(impl_->observer && !impl_->undo_joined)impl_->observer(ImportPhase::after_commit);
    return update;
}
// Rule passes record exactly one revision per changed New transaction. Stage
// small passes in full before touching the pre-write review. A mixed pass or
// any unproven replacement takes the ordinary full refresh.
bool ImportStore::refresh_draft_readiness(const RetainedRowReads& edit,std::optional<app::LedgerDraftUpdate>& update) {
    if(edit.epoch!=impl_->review_changes || edit.changed.empty() || edit.changed.size()>(edit.account_rules?8U:1U) ||
       !impl_->redo_operation.empty() || impl_->verifying || impl_->publishing_review || impl_->preparing_review)return false;
    struct Selection {Impl& state;std::int64_t selected;~Selection(){state.selected_account=selected;}} selection{*impl_,impl_->selected_account};
    ScopedStatements plans(impl_->db);
    std::map<std::string,std::int64_t> advances;
    for(const auto& id:edit.changed)++advances[id.batch];
    std::vector<app::RowView> staged;
    std::size_t remaining=8U*1024U*1024U;
    std::size_t visible_count=0,visible_index=0;
    for(const auto& id:edit.changed) {
        impl_->selected_account=account_for_batch(id.batch).identity;
        if(impl_->selected_account==selection.selected){++visible_count;visible_index=staged.size();}
        else if(!edit.account_rules)return false;
        auto saved=readiness_replacement(id,advances.at(id.batch));
        if(!saved)return false;
        const auto bytes=VerificationRows::row_size(*saved);
        if(bytes>remaining)return false;
        remaining-=bytes;
        staged.push_back(std::move(*saved));
    }
    // Other accounts also keep their balances, membership, import counts
    // and relationships. Only a single change in the selected account can
    // be published without rebuilding its ledger.
    if(visible_count==1) {
        const auto& saved=staged[visible_index];
        update=app::LedgerDraftUpdate{saved.identity,*saved.draft};
    }
    for(auto& saved:staged) {
        auto& review=impl_->reviews.at(saved.identity.batch);
        auto& item=review.rows.at(saved.identity.ordinal);
        ++review.revision;
        item.row=std::move(saved);
        item.stamp.clear(); // The next full scan must obtain the new version stamp.
    }
    return true;
}
// Compare the saved version with the exact pre-write review. Only payee,
// memo and ordinary category may differ.
std::optional<app::RowView> ImportStore::readiness_replacement(const imports::Occurrence& id,std::int64_t advances) const {
    const auto review=impl_->reviews.find(id.batch);
    if(review==impl_->reviews.end())return {};
    const auto item=review->second.rows.find(id.ordinal);
    if(item==review->second.rows.end())return {};
    auto& row=item->second.row;
    if(!row.draft || row.decision.disposition!=imports::Disposition::include || row.review_stale ||
       row.excluded_by_clear || row.matched_generated || row.restored_draft ||
       !item->second.warning.empty() || !item->second.transfer_warning.empty())return {};
    const auto info=batch(impl_->db,id.batch);
    if(info.state!=app::BatchState::pending || info.revision<advances || info.revision-advances!=review->second.revision)return {};
    auto saved=load_row(id,false);
    if(!saved.draft || saved.decision.disposition!=imports::Disposition::include ||
       saved.excluded_by_clear || saved.matched_generated || saved.review_stale)return {};
    const auto& before=row.draft->transaction.allocations();
    const auto& after=saved.draft->transaction.allocations();
    if(before.size()!=1 || after.size()!=1 || transfer_name(before.front().category) ||
       transfer_name(after.front().category))return {};
    // The ledger carries this import warning separately from the draft.
    // Changing payee ownership can clear or restore it even for identical text.
    if(app::has_repeated_payee_warning(row.source,*row.draft)!=
       app::has_repeated_payee_warning(saved.source,*saved.draft))return {};
    auto expected=*row.draft;
    expected.payee=saved.draft->payee;
    expected.payee_owner=saved.draft->payee_owner;
    expected.payee_rule=saved.draft->payee_rule;
    expected.memo=saved.draft->memo;
    expected.memo_owner=saved.draft->memo_owner;
    expected.memo_rule=saved.draft->memo_rule;
    auto parts=before;
    parts.front().category=after.front().category;
    parts.front().category_binding=after.front().category_binding;
    parts.front().category_owner=after.front().category_owner;
    parts.front().category_rule=after.front().category_rule;
    expected.transaction=expected.transaction.corrected(expected.transaction.effective_total(),std::move(parts));
    if(!same_draft(expected,*saved.draft))return {};
    // A dependent duplicate's saved target revision may need revalidation.
    Statement dependent(impl_->db,"SELECT 1 FROM versions WHERE duplicate_batch=? AND duplicate_ordinal=? LIMIT 1");
    dependent.text(1,id.batch);dependent.integer(2,integer(id.ordinal));
    if(dependent.row())return {};
    return saved;
}
void ImportStore::prepare_review(bool clean_open,const std::set<imports::Occurrence>* duplicate_endpoints) {
    diag::Span span(diag::Code::review_refresh);
    ScopedStatements plans(impl_->db);
    ScopedStatements::ReadinessBindings bindings;
    auto& active_bindings=ScopedStatements::current(impl_->db)->readiness_bindings;
    struct Guard {
        Impl& state;std::int64_t account;bool prior;
        ScopedStatements::ReadinessBindings*& active_bindings;
        ScopedStatements::ReadinessBindings* prior_bindings;
        ~Guard(){
            state.selected_account=account;
            state.preparing_review=prior;
            active_bindings=prior_bindings;
        }
    } guard{*impl_,impl_->selected_account,impl_->preparing_review,active_bindings,
            std::exchange(active_bindings,&bindings)};
    impl_->preparing_review=true;
    const auto resolved=resolved_transfers(all_transfers());
    std::string names;
    for(const auto& alias:account_aliases())names+=std::to_string(alias.account)+":"+std::to_string(alias.name.size())+":"+alias.name;
    std::set<std::string> pending;
    Statement batches(impl_->db,"SELECT id,revision,(SELECT count(*) FROM source_occurrences o WHERE o.batch=batches.id),blocked,state FROM batches WHERE state IN(0,4) OR (state=1 AND id IN(SELECT batch FROM restored_import_drafts)) ORDER BY rowid");
    while(batches.row()) {
        const auto id=batches.bytes(0);pending.insert(id);
        const bool accepted_batch=batches.integer(4)==1;
        impl_->selected_account=account_for_batch(id).identity;
        auto& review=impl_->reviews[id];review.revision=batches.integer(1);
        review.included=0;review.excluded=0;review.amounts.clear();review.warning.clear();
        if(batches.integer(3))review.warning="Resolve the blocked import before committing";
        std::set<imports::Occurrence> matched;
        std::set<std::size_t> retained_rows,removed_rows;
        {Statement kept(impl_->db,"SELECT ordinal FROM retained_transfer_rows WHERE batch=?");kept.text(1,id);while(kept.row())retained_rows.insert(static_cast<std::size_t>(kept.integer(0)));}
        {Statement removed(impl_->db,pending_removals_in_batch);removed.text(1,id);while(removed.row())removed_rows.insert(static_cast<std::size_t>(removed.integer(0)));}
        // A left join can materialize review_targets for the entire file for
        // each pending batch. The view has at most one row per occurrence.
        // Probe its indexed key only for rows with a recorded target.
        Statement rows(impl_->db,R"SQL(SELECT v.ordinal,v.revision,
          coalesce(CASE WHEN v.duplicate_batch IS NOT NULL THEN
            (SELECT h.revision FROM review_targets h WHERE h.batch=v.duplicate_batch AND h.ordinal=v.duplicate_ordinal) END,-1),
          coalesce(CASE WHEN v.duplicate_batch IS NOT NULL THEN
            (SELECT h.active FROM review_targets h WHERE h.batch=v.duplicate_batch AND h.ordinal=v.duplicate_ordinal) END,-1),
          (SELECT count(*) FROM source_associations WHERE ledger_batch=v.batch AND ledger_ordinal=v.ordinal),
          (SELECT count(*) FROM source_associations WHERE ledger_batch=v.duplicate_batch AND ledger_ordinal=v.duplicate_ordinal)
          FROM versions v
          WHERE v.batch=?1 AND (?2=0 OR EXISTS(SELECT 1 FROM restored_import_drafts r WHERE (r.batch,r.ordinal)=(v.batch,v.ordinal)))
          AND NOT EXISTS(SELECT 1 FROM accepted_transactions accepted WHERE accepted.batch=v.batch AND accepted.ordinal=v.ordinal) AND NOT EXISTS(SELECT 1 FROM generated_source_matches g WHERE g.batch=v.batch AND g.ordinal=v.ordinal) AND v.revision=(SELECT max(revision) FROM versions WHERE batch=v.batch AND ordinal=v.ordinal)
          ORDER BY v.ordinal)SQL");rows.text(1,id);rows.integer(2,accepted_batch?1:0);
        std::set<std::size_t> present;
        while(rows.row()) {
            const auto ordinal=static_cast<std::size_t>(rows.integer(0));present.insert(ordinal);
            const imports::Occurrence identity{id,ordinal};
            const bool retained=(retained_rows.empty() || retained_rows.contains(ordinal)) && !removed_rows.contains(ordinal);
            std::string stamp=retained?"kept":"excluded";
            for(int column=1;column<6;++column)stamp+=":"+std::to_string(rows.integer(column));
            auto found=review.rows.find(ordinal);
            if(found==review.rows.end() || found->second.stamp!=stamp) {
                // Do not let load_row see an older speculative result.
                review.rows.erase(ordinal);
                auto row=load_row(identity,false);
                std::string warning;
                if(!row.draft || row.decision.disposition==imports::Disposition::unresolved)
                    warning="Review possible duplicates before committing";
                else if(row.decision.disposition==imports::Disposition::duplicate) {
                    if(!row.decision.duplicate_of || row.review_stale)warning=duplicate_decision_warning;
                    else {
                        const auto& target=*row.decision.duplicate_of;
                        const auto other=load_row(target,false);
                        if(!review_merged_source(impl_->db,identity) && (other.decision.disposition!=imports::Disposition::include || !imports::candidate_basis(row.source,other.source.format=="manual" && imported_original(target)?load_row(*imported_original(target),false).source:other.source,confirmed_duplicate(impl_->db,identity,target,rows.integer(1))?imports::MatchContext::confirmed_decision:imports::MatchContext::suggestion)))
                            warning="Invalid duplicate relationship";
                    }
                }
                if(row.decision.disposition==imports::Disposition::duplicate && !warning.empty())row.review_stale=true;
                found=review.rows.emplace(ordinal,PreparedImportRow{std::move(stamp),std::move(row),std::move(warning),{},{}}).first;
                if(impl_->observer)impl_->observer(ImportPhase::review_row);
            }
            auto& item=found->second;const auto& row=item.row;
            if(!retained){if(!removed_rows.contains(ordinal))++review.excluded;continue;}
            if(!item.warning.empty())review.warning=item.warning;
            if(row.draft && (row.decision.disposition!=imports::Disposition::duplicate || !item.warning.empty())) {
                auto transfer_stamp=names;
                for(const auto& allocation:row.draft->transaction.allocations())transfer_stamp+=resolved.contains({id,ordinal,allocation.identity})?"1":"0";
                if(item.transfer_stamp!=transfer_stamp) {
                    item.transfer_stamp=std::move(transfer_stamp);item.transfer_warning.clear();
                    try {require_qif_transfers(identity,*row.draft,resolved);}
                    catch(const ImportError& error){if(error.code()!=SQLITE_CONSTRAINT)throw;item.transfer_warning=error.what();}
                }
                if(!item.transfer_warning.empty())review.warning=item.transfer_warning;
            }
            if(row.decision.disposition==imports::Disposition::include && row.draft) {
                ++review.included;review.amounts.push_back(row.draft->transaction.effective_total());
            } else {
                ++review.excluded;
                if(row.decision.duplicate_of && !matched.insert(*row.decision.duplicate_of).second)review.warning="Invalid duplicate relationship";
            }
        }
        for(auto i=review.rows.begin();i!=review.rows.end();)if(!present.contains(i->first))i=review.rows.erase(i);else ++i;
        if(!accepted_batch && present.size()+accepted_row_count(impl_->db,id)!=static_cast<std::size_t>(batches.integer(2)) && batch(impl_->db,id).state!=app::BatchState::protected_drafts)
            review.warning="Resolve the blocked import before committing";
    }
    // Group opening/repair review has cross-account dependencies. Reuse the
    // validated row images above while refreshing its aggregate warning state.
    decltype(impl_->reviewed_groups) previous;
    if(duplicate_endpoints)previous.swap(impl_->reviewed_groups);
    else impl_->reviewed_groups.clear();
    Statement groups(impl_->db,"SELECT id FROM import_groups WHERE state IN(1,2)");
    while(groups.row()) {
        const auto id=groups.bytes(0);
        // A single same-account decision does not change account openings,
        // transfer links or the original imported totals of committed batches.
        // Their current ledger entries can change independently. Re-read the
        // endpoints for reassociated bank IDs and their limits. A batch with
        // restored drafts occurs in reviews before or after the write.
        const auto prior=previous.find(id);
        if(prior!=previous.end() && prior->second.state==app::GroupState::started &&
           std::all_of(prior->second.accounts.begin(),prior->second.accounts.end(),[&](const auto& member){
               return !impl_->reviews.contains(member.batch) && batch(impl_->db,member.batch).state==app::BatchState::committed;
           })) {
            for(const auto& member:prior->second.accounts) {
                impl_->selected_account=member.account;
                for(auto it=duplicate_endpoints->lower_bound({member.batch,0});it!=duplicate_endpoints->end() && it->batch==member.batch;++it)
                    (void)load_row(*it,false);
            }
            impl_->reviewed_groups.insert(previous.extract(prior));
            continue;
        }
        impl_->reviewed_groups.emplace(id,import_group(id,clean_open));
    }
    for(auto i=impl_->reviews.begin();i!=impl_->reviews.end();)if(!pending.contains(i->first))i=impl_->reviews.erase(i);else ++i;
    impl_->review_changes=sqlite3_total_changes64(impl_->db);
}
