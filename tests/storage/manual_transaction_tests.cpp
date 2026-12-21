#include "session_test_helpers.hpp"
#include <ispentit/import_store.hpp>
#include <filesystem>
#include <algorithm>
#include <iostream>
#include <unistd.h>
#include <sys/wait.h>
#include "fault_vfs.hpp"
using namespace ispentit;
using namespace ispentit::app;
using ispentit::storage::ImportStore;
void check(bool value,const char* why){if(!value)throw std::runtime_error(why);}
template<class F> void rejects(F f){bool failed=false;try{f();}catch(const std::exception&){failed=true;}check(failed,"Expected rejection");}
imports::DraftRow manual(std::string amount="-10.00") {
    auto money=Money::parse(amount,Currency("CAD"));
    return {"2026-01-01","Manual shop","My note",Transaction::manual(money,{{"","",money}})};
}
LedgerSelectionEdit deletion(ImportStore& s,std::vector<imports::Occurrence> ids) {
    LedgerSelectionEdit r;r.action=LedgerSelectionAction::remove;r.account=s.account().identity;r.generation=s.ledger_edit_generation();r.selected=std::move(ids);return r;
}
std::string current_category(ImportStore& s,const imports::Occurrence& id) {
    const auto draft=s.transaction_accepted(id)?s.committed_entry(id).current.draft:*s.row(id).draft;
    return draft.transaction.allocations()[0].category;
}
std::vector<TransferRequest> category_requests(ImportStore& s,const std::vector<imports::Occurrence>& ids) {
    std::vector<TransferRequest> requests;
    for(const auto& id:ids) {
        const bool accepted=s.transaction_accepted(id);
        const auto draft=accepted?s.committed_entry(id).current.draft:*s.row(id).draft;
        const auto& a=draft.transaction.allocations().front();
        const bool imported=draft.transaction.original_imported_amount().has_value();
        TransferRequest r{};r.action=TransferAction::retarget;r.mode=0;r.link="category-"+id.batch;r.kept=r.link+"-kept";
        r.expected_sequence=s.transfer_sequence();r.category_id="expense";r.category_path="Expense";
        r.left=transfers::AllocationFact{{s.account().identity,id,a.identity},a.amount,draft.date,accepted?transfers::State::committed:transfers::State::draft,imported,false,!imported};
        for(const auto& b:s.batches())if(b.id==id.batch)r.batch_revision=b.revision;
        requests.push_back(r);
    }
    return requests;
}
void category_tests(const std::filesystem::path& dir) {
    const auto path=dir/"category";OperationContext context;
    const std::vector<imports::Occurrence> ids{{"accepted",0},{"pending",0},{"bank",0}};
    {auto s=ImportStore::create(path,"test-password","Categories",Currency("CAD"),"2025-01-01");
    s.apply_category_change("category",{CategoryAction::create,"expense","Expense",""},0);
    s.create_manual("accepted",manual());s.accept_all("accept");s.create_manual("pending",manual("-2.00"));
    s.ingest("bank","!Type:Bank\nD03/01/2026\nT-3.00\nPBank\n^\n",qif::DateOrder::dmy);}
    {auto s=ImportStore::open(path,"test-password");auto requests=category_requests(s,ids);
    auto bad=requests;bad[1].left->imported=true;bad[1].left->manually_entered=false;
    rejects([&]{s.assign_transfer_batch("bad-kind",bad,context);});check(!s.review_outcome("bad-kind"),"Forged source kind rejected atomically");
    bad=requests;bad[1].batch_revision++;rejects([&]{s.assign_transfer_batch("stale",bad,context);});
    OperationContext cancelled;int writes=0;cancelled.progress=[&](auto phase){if(phase=="Assigning transfers" && ++writes==2)cancelled.request();};
    rejects([&]{s.assign_transfer_batch("cancel",requests,cancelled);});check(!s.review_outcome("cancel"),"Category cancellation rolls back");
    for(const auto& id:ids)check(current_category(s,id).empty(),"Rejected batch preserves all categories");
    s.assign_transfer_batch("assign",requests,context);s.assign_transfer_batch("assign",requests,context);
    check(!s.transaction_accepted(ids[1]) && !s.imported_original(ids[1]),"Assignment neither accepts nor invents imported original");
    check(s.balance().units()==-1500,"Category preserves balance");s.verify();}
    {auto s=ImportStore::open(path,"test-password");
    for(const auto& id:ids)check(current_category(s,id)=="Expense","Mixed categories survive reopening");
    s.undo_review("undo");for(const auto& id:ids)check(current_category(s,id).empty(),"Mixed category Undo");s.verify();
    auto requests=category_requests(s,{ids[1]});s.assign_transfer_batch("single",requests,context);
    requests=category_requests(s,{ids[1]});requests[0].category_id.clear();requests[0].category_path.clear();s.assign_transfer_batch("uncategorized",requests,context);
    check(current_category(s,ids[1]).empty(),"Manual Uncategorized");s.undo_review("undo-uncategorized");check(current_category(s,ids[1])=="Expense","Manual Uncategorized Undo");s.verify();}
}
void origin_transfers(const std::filesystem::path& dir) {
    OperationContext context;const Currency cad("CAD");
    for(bool imported:{false,true})for(bool accepted:{false,true}) {
        const auto path=dir/("origin-"+std::to_string(imported)+std::to_string(accepted));
        {auto s=ImportStore::create(path,"test-password","Checking",cad,"2025-01-01");
        s.create_account(2,"Savings",cad,"2025-01-01");
        if(imported)s.ingest("entry","!Type:Bank\nD01/01/2026\nT-10.00\nPShop\n^\n",qif::DateOrder::dmy);else s.create_manual("entry",manual());
        if(accepted)s.accept_all("accept");
        auto r=category_requests(s,{{"entry",0}}).front();r.mode=1;r.category_id.clear();r.category_path.clear();r.left->ledger_entry=!imported;
        r.generated=transfers::Endpoint{2,{"~transfer-new-destination",0},"generated"};r.generated_currency=cad.definition_id();
        s.assign_transfer_batch("assign",{r},context);s.assign_transfer_batch("assign",{r},context);
        check(s.balance().units()==-1000 && s.current_ledger().size()==1,"Origin counted once");
        CategorySelection category{s.account().identity,s.ledger_edit_generation(),"",{{{"entry",0},""}}};
        s.assign_categories("release",category,context);s.assign_categories("release",category,context);s.verify();
        auto changed=category;changed.selected[0].allocation="different";rejects([&]{s.assign_categories("release",changed,context);});
        s.undo_review("undo-release");s.verify();
        s.select_account(2);check(s.balance().units()==1000 && s.current_ledger().size()==1,"One generated counterpart");s.select_account(1);s.verify();}
        {auto s=ImportStore::open(path,"test-password");s.undo_review("undo");check(s.balance().units()==-1000,"Undo retains original");s.select_account(2);check(s.balance().units()==0,"Undo removes generated draft");s.select_account(1);s.verify();}
    }
    for(bool left_imported:{false,true})for(bool right_imported:{false,true})for(int acceptance:{0,1,2,3}) {
        const bool accepted=acceptance==3;
        const auto path=dir/("pair-"+std::to_string(left_imported)+std::to_string(right_imported)+std::to_string(acceptance));
        {auto s=ImportStore::create(path,"test-password","Checking",cad,"2025-01-01");s.create_account(2,"Savings",cad,"2025-01-01");s.create_account(3,"Reserve",cad,"2025-01-01");
        for(int account:acceptance==2?std::vector<int>{2,1}:std::vector<int>{1,2}){s.select_account(account);const auto id=account==1?"left":"right";const bool imported=account==1?left_imported:right_imported;
            if(imported)s.ingest(id,std::string("!Type:Bank\nD01/01/2026\nT")+(account==1?"-10.00":"10.00")+"\nPShop\n^\n",qif::DateOrder::dmy);else s.create_manual(id,manual(account==1?"-10.00":"10.00"));
            if((acceptance==1 && account==1) || (acceptance==2 && account==2))s.accept_all("accept-one");}
        if(accepted)s.accept_all("accept");
        s.select_account(1);auto left=category_requests(s,{{"left",0}}).front();s.select_account(2);auto right=category_requests(s,{{"right",0}}).front();s.select_account(1);
        TransferRequest r{};r.action=TransferAction::merge;r.link="pair";r.kept="kept";r.expected_sequence=s.transfer_sequence();r.left=left.left;r.right=right.left;r.left->ledger_entry=!left_imported;r.right->ledger_entry=!right_imported;r.batch_revision=left.batch_revision;r.right_revision=right.batch_revision;
        if(!left_imported && !right_imported && acceptance==0) {
            const auto sheet=s.review_sheet();const auto question=std::find_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& q){return q.kind==ReviewKind::link && q.rows.size()==2;});
            check(question!=sheet.questions.end(),"Manual pair has a bounded Review suggestion");ReviewAnswer answer;answer.generation=sheet.generation;answer.question=question->key;answer.action=ReviewAction::link;for(const auto& row:question->rows)answer.selected.push_back(row.identity);
            s.answer_review("suggested-link",answer);s.verify();s.undo_review("undo-suggested-link");s.verify();r.expected_sequence=s.transfer_sequence();
        }
        auto forged=r;forged.left->ledger_entry=false;
        if(!left_imported)rejects([&]{s.apply_transfer("forged",forged);});
        s.preview_transfer(r);s.apply_transfer("link",r);s.apply_transfer("link",r);s.verify();
        check(s.balance().units()==-1000 && s.current_ledger().size()==1,"Linked left counted once");s.select_account(2);check(s.balance().units()==1000 && s.current_ledger().size()==1,"Linked right counted once");s.select_account(1);
        for(int account:{1,2}) {
            s.select_account(account);
            const auto& request=account==1?left:right;
            const auto id=request.left->endpoint.entry;
            if(s.transaction_accepted(id))continue;
            auto edit=*s.row(id).draft;
            edit.date="2026-01-03";
            const auto operation="new-date-"+std::to_string(account);
            s.edit_transaction(operation,id,request.batch_revision,{},edit);
            const auto links=s.transfers();
            const auto linked=std::find_if(links.begin(),links.end(),[](const auto& view){return view.link.identity=="pair";});
            check(linked!=links.end(),"The independent link stays in place");
            const auto& link=linked->link;
            const bool origin=link.origin.endpoint.account==account;
            check((origin?link.origin.date:link.destination.date)==edit.date &&
                (origin?link.destination.date:link.origin.date)=="2026-01-01","Only the selected independent date changes");
            s.verify();
            s.undo_transaction_edit("undo-"+operation,operation);
            s.verify();
        }
        s.select_account(1);
        if(!accepted)s.accept_all("accept-linked");
        s.verify();
        for(int account:{1,2}) {
            s.select_account(account);const imports::Occurrence id{account==1?"left":"right",0};
            CategorySelection category{account,s.ledger_edit_generation(),"",{{id,""}}};
            const auto op="release-"+std::to_string(account);s.assign_categories(op,category,context);s.verify();
            check(s.balance().units()==(account==1?-1000:1000),"Category release keeps selected independent posting");
            s.select_account(3-account);check(s.balance().units()==(account==1?1000:-1000),"Category release keeps counterpart");s.select_account(account);
            s.undo_review("undo-"+op);s.verify();
            auto retarget=category_requests(s,{id}).front();retarget.mode=1;retarget.category_id.clear();retarget.category_path.clear();retarget.left->ledger_entry=!retarget.left->imported;retarget.link="pair";retarget.kept="retarget-kept-"+std::to_string(account);retarget.generated=transfers::Endpoint{3,{"~transfer-retarget-"+std::to_string(account),0},"generated"};retarget.generated_currency=cad.definition_id();
            s.assign_transfer_batch("retarget-"+std::to_string(account),{retarget},context);s.verify();
            s.select_account(3-account);check(s.balance().units()==(account==1?1000:-1000),"Retarget preserves former independent counterpart");s.select_account(3);check(s.balance().units()==(account==1?1000:-1000),"Retarget generates one opposite posting");s.select_account(account);
            s.undo_review("undo-retarget-"+std::to_string(account));s.verify();
            auto entry=s.committed_entry(id);auto edit=entry.current.draft;edit.date="2026-01-02";
            std::int64_t revision=0;for(const auto& batch:s.batches())if(batch.id==id.batch)revision=batch.revision;
            s.edit_transaction("date-"+std::to_string(account),id,revision,entry.token,edit);s.verify();
            s.undo_transaction_edit("undo-date-"+std::to_string(account),"date-"+std::to_string(account));s.verify();
            const auto remove=deletion(s,{id});bool stayed=false;try{s.edit_transactions("delete-"+std::to_string(account),remove,context);}catch(const std::exception& error){stayed=std::string(error.what())=="These transactions are linked to other accounts. They stay in this account.";}
            check(stayed,"Linked posting stays");s.verify();
            check(s.balance().units()==(account==1?-1000:1000),"Delete leaves the selected linked posting");s.select_account(3-account);check(s.balance().units()==(account==1?1000:-1000),"Delete leaves the other account");s.select_account(account);
            if(accepted && !left_imported && right_imported){
                for(const bool both:{false,true}){
                    auto choice=deletion(s,{id});
                    choice.delete_counterparts=both;
                    choice.keep_counterpart=!both;
                    const auto preview=s.preview_deletion(choice,context);
                    check(preview.counterpart && preview.counterpart->imported==(account==1),"The preview distinguishes independently imported and manual counterparts");
                    const auto operation="delete-pair-"+std::to_string(account)+"-"+std::to_string(both);
                    s.edit_transactions(operation,choice,context);
                    check(s.current_ledger().empty() && s.balance().units()==0,"The selected posting is removed");
                    s.select_account(3-account);
                    check(s.current_ledger().size()==(both?0u:1u),"The independent counterpart follows the chosen option");
                    if(!both)
                        check(s.current_ledger().front().draft.transaction.allocations().front().category.empty(),"Keep makes the independent counterpart Uncategorized");
                    s.select_account(2);
                    check(!s.evidence("right").empty(),"The independent bank record remains");
                    s.verify();
                    s.undo_action("undo-"+operation,s.preview_undo(operation,s.action_token()));
                    s.select_account(1);check(s.balance().units()==-1000,"Undo restores the manual posting");
                    s.select_account(2);check(s.balance().units()==1000,"Undo restores the imported posting");
                    s.select_account(account);s.verify();
                }
            }
        }
        s.select_account(1);}
        {auto s=ImportStore::open(path,"test-password");check(s.balance().units()==-1000,"Pair reopen left");s.select_account(2);check(s.balance().units()==1000,"Pair reopen right");s.verify();}
    }
}
void undo_manual_after_transfer_assignment(const std::filesystem::path& dir) {
    const Currency cad("CAD");
    const auto path=dir/"undo-manual-after-transfer";
    {
        auto store=ImportStore::create(path,"test-password","Transfer destination",cad,"2025-01-01");
        store.create_account(2,"Transaction account",cad,"2025-01-01");
        store.create_account(3,"Selected account",cad,"2025-01-01");
        store.select_account(2);
        const auto id=store.create_manual("entry",manual());
        auto assignment=category_requests(store,{id}).front();
        assignment.mode=1;
        assignment.category_id.clear();
        assignment.category_path.clear();
        assignment.left->ledger_entry=true;
        assignment.generated=transfers::Endpoint{1,{"~transfer-undo-manual",0},"generated"};
        assignment.generated_currency=cad.definition_id();
        OperationContext context;
        store.assign_transfer_batch("assign",{assignment},context);
        store.select_account(1);
        check(store.balance()==Money(1000,cad),"Assignment creates the counterpart");
        store.select_account(3);

        store.undo_action("undo-assign",store.preview_undo("assign",store.action_token()));
        check(store.account().identity==3,"Undo assignment preserves the selected account");
        const auto preview=store.preview_undo("entry",store.action_token());
        check(preview.accounts==std::vector<std::int64_t>{1,2},"The reversed transfer still contributes both accounts to the preview");
        store.select_account(1);
        check(store.balance()==Money(0,cad) && store.current_ledger().empty(),"Undo assignment removes the counterpart");
        store.select_account(2);
        check(store.balance()==Money(-1000,cad) && store.row(id).draft.has_value(),"Undo assignment keeps the original posting");
        store.select_account(3);

        bool reached_commit=false;
        store.observer([&](auto phase){
            if(phase==storage::ImportPhase::before_commit){
                reached_commit=true;
                throw std::runtime_error("Interrupted manual Undo");
            }
        });
        rejects([&]{store.undo_action("undo-entry",preview);});
        store.observer({});
        check(reached_commit && store.account().identity==3,"Failed Undo restores the selected account");
        check(!store.undo_action_outcome("undo-entry",preview) && store.action_token()==preview.token,
              "An interrupted Undo preserves the posting and history");
        store.select_account(2);
        check(store.balance()==Money(-1000,cad) && store.row(id).draft.has_value(),"An interrupted Undo keeps the original posting");
        store.select_account(3);

        store.undo_action("undo-entry",preview);
        check(store.account().identity==3,"Undo addition preserves the selected account");
        check(store.undo_action_outcome("undo-entry",preview).has_value(),"Undo addition saves a durable receipt");
        store.select_account(2);
        check(store.balance()==Money(0,cad) && store.current_ledger().empty(),"Undo addition removes the posting from its own account");
        store.select_account(3);
        const auto redo=store.redo_history();
        check(redo.size()==2 && redo.front().id=="entry" && redo.back().id=="assign","Redo keeps the addition before its transfer assignment");
        store.redo_action("redo-entry",{store.action_token(),redo.front(),{},{}});
        check(store.account().identity==3,"Redo addition preserves the selected account");
        const auto pending=store.redo_history();
        check(pending.size()==1 && pending.front().id=="assign","Redo addition leaves the transfer assignment available");
        store.select_account(2);
        check(store.balance()==Money(-1000,cad) && store.row({"redo-entry",0}).draft.has_value(),"Redo restores the original posting");
        store.verify();
    }
    auto reopened=ImportStore::open(path,"test-password");
    check(reopened.balance()==Money(0,cad) && reopened.current_ledger().empty(),"Reopen keeps the counterpart removed");
    reopened.select_account(2);
    check(reopened.balance()==Money(-1000,cad) && reopened.row({"redo-entry",0}).draft.has_value(),"Reopen keeps the replayed addition");
    reopened.verify();
}
void redo_acceptance_after_transfer_undo(const std::filesystem::path& dir) {
    const Currency cad("CAD");
    const auto path=dir/"redo-acceptance-after-transfer";
    const imports::Occurrence prior{"prior",0},pending{"pending",0};
    {
        auto store=ImportStore::create(path,"test-password","Checking",cad,"2025-01-01");
        store.create_account(2,"Savings",cad,"2025-01-01");
        store.ingest(prior.batch,"!Type:Bank\nD01/01/2026\nT-2.00\nPPrior purchase\n^\n",qif::DateOrder::dmy);
        store.accept_all("accept-prior",true);
        store.ingest(pending.batch,"!Type:Bank\nD02/01/2026\nT-3.00\nPPending purchase\n^\n",qif::DateOrder::dmy);
        store.accept_all("accept",true);
        const auto publication_sequence=store.transfer_sequence();

        store.select_account(2);
        const auto id=store.create_manual("entry",manual());
        auto assignment=category_requests(store,{id}).front();
        assignment.mode=1;
        assignment.category_id.clear();
        assignment.category_path.clear();
        assignment.left->ledger_entry=true;
        assignment.generated=transfers::Endpoint{1,{"~transfer-acceptance-gap",0},"generated"};
        assignment.generated_currency=cad.definition_id();
        OperationContext context;
        store.assign_transfer_batch("assign",{assignment},context);

        const auto undo=[&](const char* operation,const char* action){
            const auto preview=store.preview_undo(action,store.action_token());
            store.undo_action(operation,preview);
            check(store.undo_action_outcome(operation,preview).has_value(),"Undo saves an exact receipt");
        };
        undo("undo-assign","assign");
        undo("undo-entry","entry");
        check(store.transfers().empty() && store.transfer_sequence()>publication_sequence,
              "Undo removes the transient transfer history without rewinding its sequence");
        undo("undo-accept","accept");
        check(store.account().identity==2 && store.balance()==Money(0,cad),"Undo keeps the selected account and removes its manual posting");
        store.select_account(1);
        check(store.transaction_accepted(prior) && !store.transaction_accepted(pending),"Undo reverses only the last acceptance");
        check(store.committed_balance()==Money(-200,cad) && store.balance()==Money(-500,cad),"Undo preserves the exact ledger balance");

        const auto redo=store.redo_history();
        check(redo.size()==3 && redo.front().id=="accept","Acceptance is the first replay");
        const UndoPreview preview{store.action_token(),redo.front(),{},{}};
        bool reached_commit=false;
        store.observer([&](auto phase){
            if(phase==storage::ImportPhase::before_commit){
                reached_commit=true;
                throw std::runtime_error("Interrupted acceptance Redo");
            }
        });
        rejects([&]{store.redo_action("redo-accept",preview);});
        store.observer({});
        check(reached_commit && !store.redo_action_outcome("redo-accept",preview) && store.action_token()==preview.token,
              "Interrupted Redo preserves the original history and receipt state");
        check(!store.transaction_accepted(pending) && store.committed_balance()==Money(-200,cad),
              "Interrupted Redo leaves the previous acceptance in effect");
        store.redo_action("redo-accept",preview);
        check(store.redo_action_outcome("redo-accept",preview).has_value(),"Acceptance Redo saves a durable receipt across the gap");
        check(store.transaction_accepted(prior) && store.transaction_accepted(pending),"Redo restores the acceptance membership");
        check(store.committed_balance()==Money(-500,cad) && store.balance()==Money(-500,cad),"Redo reconciles exact balances");
        check(store.redo_history().size()==2 && store.redo_history().front().id=="entry","Redo preserves the later pending actions");
        store.verify();
    }
    auto reopened=ImportStore::open(path,"test-password");
    check(reopened.transaction_accepted(prior) && reopened.transaction_accepted(pending) &&
          reopened.committed_balance()==Money(-500,cad),"Reopen preserves the replayed acceptance");
    reopened.verify();
}
void new_transfer_date(const std::filesystem::path& dir) {
    const Currency cad("CAD");
    const imports::Occurrence id{"entry",0};
    const std::string original="2026-01-01",corrected="2026-02-02";
    const auto base=dir/"new-transfer-date";
    auto assign=[&](ImportStore& store){
        store.create_account(2,"Savings",cad,"2025-01-01");
        store.create_manual(id.batch,manual());
        auto request=category_requests(store,{id}).front();
        request.mode=1;request.category_id.clear();request.category_path.clear();request.left->ledger_entry=true;
        request.generated=transfers::Endpoint{2,{"~transfer-date-destination",0},"generated"};
        request.generated_currency=cad.definition_id();
        OperationContext context;
        store.assign_transfer_batch("assign",{request},context);
    };
    auto dates=[&](ImportStore& store,const std::string& expected,const std::string& counterpart){
        const auto view=store.transfers().front();
        check(store.row(id).draft->date==expected && view.link.origin.date==expected &&
            view.link.destination.date==counterpart && view.link.identity=="category-entry" &&
            view.link.origin.state==transfers::State::draft && !view.link.unresolved,"Origin date and link agree");
        check(store.balance().units()==-1000,"Transfer date preserves origin balance");
        store.select_account(2);
        check(store.balance().units()==1000 && store.current_ledger().front().draft.date==counterpart,"Counterpart date and balance agree");
        store.select_account(1);
    };
    auto save=[&](ImportStore& store,std::string_view operation){
        auto edit=*store.row(id).draft;
        edit.date=corrected;
        store.edit_transaction(operation,id,store.batches().front().revision,{},edit);
    };
    {auto store=ImportStore::create(base,"test-password","Checking",cad,"2025-01-01");assign(store);}
    const auto path=dir/"new-transfer-date-success";
    std::filesystem::copy_file(base,path);
    {
        auto store=ImportStore::open(path,"test-password");
        auto edit=*store.row(id).draft;
        const auto revision=store.batches().front().revision;
        edit.date="2026-02-30";
        rejects([&]{store.edit_transaction("invalid",id,revision,{},edit);});
        edit.date=corrected;edit.memo="Other change";
        rejects([&]{store.edit_transaction("mixed",id,revision,{},edit);});
        dates(store,original,original);
        edit.memo="My note";
        store.edit_transaction("date",id,revision,{},edit);
        store.edit_transaction("date",id,revision,{},edit);
        dates(store,corrected,corrected);
        store.verify();
        const auto action=store.action_head();
        check(action && action->label=="Correct transfer date","A transfer date correction is one labeled action");
        store.undo_action("undo-date",store.preview_undo(action->id,store.action_token()));
        dates(store,original,original);
        store.verify();
        UndoPreview redo;redo.action=store.redo_history().front();redo.token=store.action_token();
        store.redo_action("redo-date",redo);
        dates(store,corrected,corrected);
        store.verify();
        test_session::close_reopen(store,path,"test-password");
        dates(store,corrected,corrected);
        store.verify();
    }
    for(auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}){
        const bool committed=phase==storage::ImportPhase::after_commit;
        const auto trial=dir/(committed?"date-after-commit":"date-before-commit");
        std::filesystem::copy_file(base,trial);
        auto store=ImportStore::open(trial,"test-password");
        const auto revision=store.batches().front().revision;
        auto edit=*store.row(id).draft;edit.date=corrected;
        store.observer([&](auto event){if(event==phase)throw std::runtime_error("Injected edit interruption");});
        rejects([&]{store.edit_transaction("date",id,revision,{},edit);});
        store.observer({});
        check(store.review_outcome("date").has_value()==committed,"Date save has an accurate durable receipt");
        dates(store,committed?corrected:original,committed?corrected:original);
        store.edit_transaction("date",id,revision,{},edit);
        dates(store,corrected,corrected);
        store.verify();
    }
    {
        const auto trial=dir/"date-with-bank-match";
        std::filesystem::copy_file(base,trial);
        auto store=ImportStore::open(trial,"test-password");
        store.select_account(2);
        store.ingest("bank","!Type:Bank\nD01/01/2026\nT10.00\nPBank transfer\n^\n",qif::DateOrder::dmy);
        TransferRequest match{};match.action=TransferAction::propose_match;match.link="category-entry";
        match.expected_sequence=store.transfer_sequence();
        match.evidence=transfers::BankEvidence{{2,{"bank",0},"source-0"},Money(1000,cad),original};
        store.apply_transfer("match",match);
        store.select_account(1);
        rejects([&]{save(store,"protected-proposal");});
        check(store.row(id).draft->date==original && !store.review_outcome("protected-proposal"),"A proposed bank match protects the date");
        store.select_account(2);
        store.commit("bank",0,"accept-bank");
        store.select_account(1);
        rejects([&]{save(store,"protected-match");});
        check(store.row(id).draft->date==original && !store.review_outcome("protected-match"),"An attached bank match protects the date");
        store.verify();
        auto edit=*store.row(id).draft;
        edit.date=corrected;
        const auto revision=store.batches().front().revision;
        const auto preview=store.edit_manual_transfer("preview-break-bank",id,revision,edit,{});
        check(!preview.confirmation.empty() && store.row(id).draft->date==original,"Editing a bank-matched manual origin requires confirmation");
        store.edit_manual_transfer("break-bank",id,revision,edit,{{},preview.generation});
        check(store.row(id).draft->date==corrected && store.transfers().front().link.unresolved,"Confirmed edit releases the bank-matched link");
        store.select_account(2);
        check(store.committed_balance().units()==1000 && store.committed_entry({"bank",0}).current.draft.date==original,
            "Releasing the link preserves the accepted bank posting");
        store.select_account(1);
        store.verify();
        store.undo_transaction_edit("undo-break-bank","break-bank");
        check(store.row(id).draft->date==original && store.transfers().front().link.destination.attached_evidence.has_value(),
            "Undo restores the bank-matched relationship");
        store.verify();
    }
    {
        auto store=ImportStore::open(base,"test-password");
        for(int failure:{SQLITE_FULL,SQLITE_IOERR_WRITE}){
            fault_vfs::arm(1,failure);
            bool failed=false;
            try{save(store,"io-date");}catch(const std::exception&){failed=true;}
            const auto fired=fault_vfs::fired;
            fault_vfs::disarm();
            check(failed && fired && !store.review_outcome("io-date"),"Failed transfer date write is unacknowledged");
            dates(store,original,original);
        }
        store.select_account(2);
        TransferRequest accept{};accept.action=TransferAction::accept;accept.link="category-entry";accept.expected_sequence=store.transfer_sequence();
        store.apply_transfer("accept-unmatched",accept);
        accept.action=TransferAction::commit_local;accept.expected_sequence=store.transfer_sequence();
        store.apply_transfer("accept-destination",accept);
        store.select_account(1);
        save(store,"date");
        dates(store,corrected,original);
        store.verify();
    }
}
void edit_manual_transfer(const std::filesystem::path& dir) {
    const Currency cad("CAD");
    const auto path=dir/"edit-manual-transfer";
    const imports::Occurrence origin{"origin",0},peer{"peer",0};
    auto store=ImportStore::create(path,"test-password","Checking",cad,"2025-01-01");
    store.create_account(2,"Savings",cad,"2025-01-01");
    store.create_account(3,"Reserve",cad,"2025-01-01");
    store.select_account(2);store.create_manual(peer.batch,manual("10.00"));
    store.select_account(1);store.create_manual(origin.batch,manual("10.00"));
    auto assignment=category_requests(store,{origin}).front();
    assignment.mode=1;assignment.category_id.clear();assignment.category_path.clear();assignment.left->ledger_entry=true;
    assignment.generated=transfers::Endpoint{2,{"~transfer-editor-original",0},"generated"};
    assignment.generated_currency=cad.definition_id();
    OperationContext context;
    store.assign_transfer_batch("assign",{assignment},context);
    const auto revision=[&]{return store.batches().front().revision;};
    auto edit=*store.row(origin).draft;
    auto splits=edit.transaction.allocations();
    const Money corrected_amount(-1000,cad);
    splits.front().amount=corrected_amount;splits.front().memo="Corrected split memo";
    edit.transaction=edit.transaction.corrected(corrected_amount,std::move(splits));
    edit.payee="Corrected payee";edit.memo="Corrected memo";
    const auto has_review_match=[&]{
        const auto sheet=store.review_sheet();
        return std::any_of(sheet.questions.begin(),sheet.questions.end(),[&](const auto& question){
            const auto contains=[&](const auto& identity){return std::any_of(question.rows.begin(),question.rows.end(),[&](const auto& row){return row.identity==identity;});};
            return question.kind==ReviewKind::link && contains(origin) && contains(peer);
        });
    };
    check(!has_review_match(),"Same signs must not be suggested as a transfer");
    const auto original_revision=revision();
    for(const int code:{SQLITE_FULL,SQLITE_IOERR_WRITE}){
        fault_vfs::arm(1,code);
        bool failed=false;
        try{store.edit_manual_transfer("correct",origin,original_revision,edit,{});}
        catch(const std::exception&){failed=true;}
        const bool fired=fault_vfs::fired;
        fault_vfs::disarm();
        check(fired && failed && !store.review_outcome("correct") &&
            store.row(origin).draft->transaction.effective_total().units()==1000 &&
            store.transfers().front().link.destination.amount.units()==-1000,"Failed writes preserve both postings");
    }
    store.observer([](auto phase){if(phase==storage::ImportPhase::before_commit)throw std::runtime_error("Interrupted transfer edit");});
    rejects([&]{store.edit_manual_transfer("correct",origin,original_revision,edit,{});});
    store.observer({});
    check(store.row(origin).draft->transaction.effective_total().units()==1000 &&
          store.transfers().front().link.destination.amount.units()==-1000 && !store.review_outcome("correct"),
          "Interrupted correction preserves both amounts");
    store.observer([](auto phase){if(phase==storage::ImportPhase::after_commit)throw std::runtime_error("Lost transfer acknowledgement");});
    rejects([&]{store.edit_manual_transfer("correct",origin,original_revision,edit,{});});
    store.observer({});
    check(store.review_outcome("correct").has_value(),"The correction has one durable receipt");
    store.edit_manual_transfer("correct",origin,original_revision,edit,{});
    const auto corrected=store.transfers().front();
    check(corrected.link.identity==assignment.link && corrected.link.origin.amount.units()==-1000 &&
        corrected.link.destination.amount.units()==1000 && corrected.payee=="Corrected payee" &&
        corrected.memo=="Corrected split memo" && has_review_match(),"One save updates the generated posting and Review");
    store.verify();
    const auto undo=[&](std::string_view operation){const auto head=store.action_head();store.undo_action(operation,store.preview_undo(head->id,store.action_token()));};
    const auto redo=[&](std::string_view operation){UndoPreview pending;pending.action=store.redo_history().front();pending.token=store.action_token();store.redo_action(operation,pending);};
    undo("undo-correct");
    check(store.transfers().front().link.destination.amount.units()==-1000 && !has_review_match(),"One Undo restores both postings and Review");
    redo("redo-correct");
    check(has_review_match(),"Redo refreshes Review");
    store.verify();
    {
        const auto sheet=store.review_sheet();
        const auto suggested=std::find_if(sheet.questions.begin(),sheet.questions.end(),[&](const auto& q){
            return q.kind==ReviewKind::link && q.rows.size()==2 && q.rows.front().identity==origin && q.rows.back().identity==peer;
        });
        check(suggested!=sheet.questions.end(),"The corrected entries have a single Review link");
        ReviewAnswer match;
        match.generation=sheet.generation;match.question=suggested->key;match.action=ReviewAction::link;match.selected={origin,peer};
        store.answer_review("link-peer",match);
        check(store.transfers().front().link.destination.endpoint.entry==peer,"Review links the two original postings");
        auto changed=*store.row(origin).draft;
        auto parts=changed.transaction.allocations();
        const Money updated(-1200,cad);parts.front().amount=updated;
        changed.transaction=changed.transaction.corrected(updated,std::move(parts));
        const auto preview=store.edit_manual_transfer("preview-break-peer",origin,revision(),changed,{});
        check(!preview.confirmation.empty(),"An incompatible independent posting requires confirmation");
        store.edit_manual_transfer("break-peer",origin,revision(),changed,{{},preview.generation});
        store.select_account(2);
        check(store.current_ledger().size()==1 && store.balance().units()==1000,"Breaking a link preserves the independent posting");
        store.select_account(1);
        store.verify();
        undo("undo-break-peer");
        undo("undo-link-peer");
        store.verify();
    }
    const auto draft=*store.row(origin).draft;
    app::ManualTransferEdit retarget{{{0,3}},{}};
    const auto token=store.action_token();
    const auto proposal=store.edit_manual_transfer("preview-retarget",origin,revision(),draft,retarget);
    check(!proposal.confirmation.empty() && store.action_token()==token && !store.review_outcome("preview-retarget"),
        "The transfer break prompt leaves postings and Undo untouched");
    retarget.confirmed_generation=proposal.generation-1;
    rejects([&]{store.edit_manual_transfer("stale-retarget",origin,revision(),draft,retarget);});
    retarget.confirmed_generation=proposal.generation;
    store.edit_manual_transfer("retarget",origin,revision(),draft,retarget);
    const auto links=store.transfers();
    check(std::any_of(links.begin(),links.end(),[](const auto& view){return view.link.destination.endpoint.account==3 &&
          view.link.destination.state==transfers::State::draft;}),"Confirmed retarget creates the replacement entry");
    store.select_account(2);
    check(store.current_ledger().size()==1 && store.current_ledger().front().identity==peer,"Retarget removes the old generated entry and preserves the independent posting");
    store.select_account(1);
    store.verify();
    undo("undo-retarget");
    check(has_review_match(),"Retarget Undo restores the old link and removes the replacement");
    store.verify();
    redo("redo-retarget");
    store.verify();
    auto split_edit=*store.row(origin).draft;
    auto parts=split_edit.transaction.allocations();
    parts.push_back({"","Extra split",Money(100,cad),{},"extra-split"});
    split_edit.transaction=split_edit.transaction.corrected(Money(-900,cad),parts);
    store.edit_manual_transfer("add-split",origin,revision(),split_edit,{});
    check(store.row(origin).draft->transaction.allocations().size()==2,"A linked original accepts an additional balanced split");
    parts.erase(parts.begin());
    split_edit.transaction=split_edit.transaction.corrected(Money(100,cad),parts);
    const auto remove=store.edit_manual_transfer("preview-remove-split",origin,revision(),split_edit,{});
    check(!remove.confirmation.empty(),"Removing a linked split requires confirmation");
    store.edit_manual_transfer("remove-split",origin,revision(),split_edit,{{},remove.generation});
    undo("undo-remove-split");
    store.verify();
    test_session::close_reopen(store,path,"test-password");
    store.select_account(3);
    check(store.current_ledger().size()==1 && store.balance().units()==1000,"Reopen retains the generated destination");
}
void review_reopens_broken_manual_pair(const std::filesystem::path& dir) {
    const Currency cad("CAD");
    const auto path=dir/"broken-manual-review-link";
    auto store=ImportStore::create(path,"test-password","Checking",cad,"2025-01-01");
    store.create_account(2,"Savings",cad,"2025-01-01");
    const auto left=store.create_manual("left-manual",manual());
    store.select_account(2);
    const auto right=store.create_manual("right-manual",manual("10.00"));
    const auto find_pair=[&](const ReviewSheet& sheet){
        return std::find_if(sheet.questions.begin(),sheet.questions.end(),[&](const auto& q){
            return q.kind==ReviewKind::link && q.rows.size()==2 && q.rows.front().identity==left && q.rows.back().identity==right;
        });
    };
    const auto answer_pair=[&](std::string_view operation,ReviewAction action){
        const auto sheet=store.review_sheet();
        const auto question=find_pair(sheet);
        check(question!=sheet.questions.end(),"Review offers the exact manual pair");
        ReviewAnswer answer;
        answer.generation=sheet.generation;answer.question=question->key;answer.action=action;
        if(action==ReviewAction::link)answer.selected={left,right};
        store.answer_review(operation,answer);
    };
    const auto offered=[&]{const auto sheet=store.review_sheet();return find_pair(sheet)!=sheet.questions.end();};
    answer_pair("first-link",ReviewAction::link);
    check(!offered(),"The current Link closes the pair");

    store.select_account(1);
    const auto original=*store.row(left).draft;
    auto changed=original;
    auto parts=changed.transaction.allocations();
    parts.front().amount=Money(-1200,cad);
    changed.transaction=changed.transaction.corrected(parts.front().amount,parts);
    const auto revision=[&]{return store.batches().front().revision;};
    const auto preview=store.edit_manual_transfer("break-link",left,revision(),changed,{});
    check(!preview.confirmation.empty(),"Amount edit asks before breaking the independent Link");
    store.edit_manual_transfer("break-link",left,revision(),changed,{{},preview.generation});
    check(!offered(),"The different amounts remain outside Review matching policy");
    store.edit_transaction("restore-match-amount",left,revision(),{},original);

    for(const auto account:{1,2}){
        store.select_account(account);
        const auto& id=account==1?left:right;
        auto request=category_requests(store,{id}).front();
        request.mode=1;request.category_id.clear();request.category_path.clear();request.left->ledger_entry=true;
        request.generated=transfers::Endpoint{3-account,{"~transfer-"+id.batch+"-replacement",0},"generated"};
        request.generated_currency=cad.definition_id();
        store.apply_transfer("assign-"+id.batch,request);
    }
    for(const auto account:{1,2}){
        store.select_account(account);
        check(store.current_ledger().size()==2 && store.balance().units()==(account==1?-2000:2000),"Each account has an original and a generated copy");
    }
    check(offered(),"The earlier, broken Link must let Review offer the pair again");
    test_session::close_reopen(store,path,"test-password");
    check(offered(),"The pair remains available after close and reopen");

    answer_pair("reject-pair",ReviewAction::not_linked);
    check(!offered(),"Not this transfer suppresses the pair");
    store.undo_review("undo-rejection");
    check(offered(),"Undo of Not this transfer makes the pair available again");
    answer_pair("link-again",ReviewAction::link);
    check(!offered(),"The replacement Link closes the pair again");
    for(const auto account:{1,2}){
        store.select_account(account);
        const auto ledger=store.current_ledger();
        check(ledger.size()==1 && ledger.front().identity==(account==1?left:right) &&
              store.balance().units()==(account==1?-1000:1000),"Link keeps the two originals and removes both generated copies");
    }
    store.verify();
    store.undo_review("undo-new-link");
    check(offered(),"Undo of the replacement Link returns the pair to Review");
    answer_pair("reject-again",ReviewAction::not_linked);
    test_session::close_reopen(store,path,"test-password");
    check(!offered(),"Explicit rejection survives close and reopen");
    store.verify();
}

void origin_import_undo(const std::filesystem::path& dir) {
    const Currency cad("CAD");const auto path=dir/"origin-import-undo";
    {auto s=ImportStore::create(path,"test-password","Checking",cad,"2025-01-01");s.create_account(2,"Savings",cad,"2025-01-01");s.ingest("bank","!Type:Bank\nD01/01/2026\nT-10.00\nPBank\n^\n",qif::DateOrder::dmy);auto left=category_requests(s,{{"bank",0}}).front();
    s.select_account(2);s.create_manual("manual",manual("10.00"));auto right=category_requests(s,{{"manual",0}}).front();right.left->ledger_entry=true;s.select_account(1);
    TransferRequest r{};r.action=TransferAction::merge;r.link="pair";r.kept="kept";r.expected_sequence=s.transfer_sequence();r.left=left.left;r.right=right.left;r.batch_revision=left.batch_revision;r.right_revision=right.batch_revision;s.apply_transfer("link",r);s.verify();
    test_session::close_reopen(s,path,"test-password");const auto preview=s.review_import_undo("bank");s.undo_import("undo-bank","bank",preview.token);check(s.balance().units()==0,"Import undo removes imported posting");s.select_account(2);check(s.balance().units()==1000 && s.current_ledger().size()==1,"Import undo preserves independent manual posting");check(!s.imported_original({"manual",0}),"Import undo invents no manual source");s.verify();}
    {auto s=ImportStore::open(path,"test-password");s.select_account(2);check(s.balance().units()==1000,"Manual counterpart survives import undo reopen");s.verify();}
}
void origin_splits(const std::filesystem::path& dir) {
    const Currency cad("CAD");OperationContext context;
    for(auto units:{-1200,1200,0})for(bool accepted:{false,true}) {
        const auto path=dir/("split-"+std::to_string(units)+std::to_string(accepted));
        auto s=ImportStore::create(path,"test-password","Checking",cad,"2025-01-01");s.create_account(2,"Savings",cad,"2025-01-01");
        auto input=manual();input.transaction=Transaction::manual(Money(units+200,cad),{{"","",Money(units,cad)},{"","",Money(200,cad)}});s.create_manual("entry",input);if(accepted)s.accept_all("accept");
        const imports::Occurrence id{"entry",0};auto request=category_requests(s,{id}).front();request.mode=1;request.category_id.clear();request.category_path.clear();request.left->ledger_entry=true;request.generated=transfers::Endpoint{2,{"~transfer-split",0},"generated"};request.generated_currency=cad.definition_id();
        auto bad=request;bad.generated_currency=Currency("USD").definition_id();rejects([&]{s.assign_transfer_batch("currency",{bad},context);});bad=request;bad.batch_revision++;rejects([&]{s.assign_transfer_batch("stale",{bad},context);});
        s.assign_transfer_batch("assign",{request},context);check(s.balance().units()==units+200,"Split source counted once");s.select_account(2);check(s.balance().units()==-units,"Only selected split transferred");s.select_account(1);s.verify();
        s.accept_all("accept-all",true);const auto entry=s.committed_entry(id);auto edit=entry.current.draft;auto aa=edit.transaction.allocations();aa[0].amount=Money(units+1,cad);edit.transaction=edit.transaction.corrected(Money(units+201,cad),aa);
        std::int64_t revision=0;for(const auto& b:s.batches())if(b.id==id.batch)revision=b.revision;
        s.edit_transaction("amount",id,revision,entry.token,edit);check(s.balance().units()==units+201,"Manual split correction");s.select_account(2);check(s.balance().units()==-units,"Accepted generated counterpart preserved");s.select_account(1);s.verify();
        s.undo_transaction_edit("undo-amount","amount");s.verify();
        CategorySelection category{1,s.ledger_edit_generation(),"",{{id,request.left->endpoint.allocation}}};s.assign_categories("release",category,context);s.verify();s.select_account(2);check(s.balance().units()==-units,"Category preserves accepted generated counterpart");s.select_account(1);s.undo_review("undo-release");s.verify();
    }
}
std::vector<TransferRequest> manual_assignments(ImportStore& s) {
    auto requests=category_requests(s,{{"one",0},{"two",0}});
    for(auto& r:requests){r.mode=1;r.category_id.clear();r.category_path.clear();r.left->ledger_entry=true;r.generated=transfers::Endpoint{2,{"~transfer-"+r.link,0},"generated"};r.generated_currency=Currency("CAD").definition_id();}
    return requests;
}
void origin_recovery(const std::filesystem::path& dir) {
    const auto base=dir/"origin-base";
    {auto s=ImportStore::create(base,"test-password","Checking",Currency("CAD"),"2025-01-01");s.create_account(2,"Savings",Currency("CAD"),"2025-01-01");s.create_manual("one",manual());s.accept_all("accept");s.create_manual("two",manual("-2.00"));}
    const auto check_atomic=[](ImportStore& s){s.select_account(1);check(s.balance().units()==-1200 && s.current_ledger().size()==2,"Fault preserves independent origins");s.select_account(2);const auto amount=s.balance().units();check((amount==0 && s.current_ledger().empty()) || (amount==1200 && s.current_ledger().size()==2),"Transfer assignment is atomic");s.select_account(1);s.verify();};
    {const auto trial=dir/"origin-cancel";std::filesystem::copy_file(base,trial);auto s=ImportStore::open(trial,"test-password");const auto requests=manual_assignments(s);OperationContext c;int n=0;c.progress=[&](auto phase){if(phase=="Assigning transfers" && ++n==2)c.request();};rejects([&]{s.assign_transfer_batch("assign",requests,c);});check(!s.review_outcome("assign"),"Cancelled transfer has no receipt");check_atomic(s);}
    for(int nth:{1,2,4,8,16,32,64,128,256,512}) {
        const auto trial=dir/("origin-fault-"+std::to_string(nth));std::filesystem::copy_file(base,trial);std::vector<TransferRequest> requests;bool fired;
        {auto s=ImportStore::open(trial,"test-password");requests=manual_assignments(s);OperationContext c;fault_vfs::arm(nth,nth%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{s.assign_transfer_batch("assign",requests,c);}catch(...){}fired=fault_vfs::fired;fault_vfs::disarm();}
        {auto s=ImportStore::open(trial,"test-password");check_atomic(s);OperationContext c;s.assign_transfer_batch("assign",requests,c);check_atomic(s);s.undo_review("undo");check_atomic(s);s.select_account(2);check(s.balance().units()==0,"Fault retry Undo removes only generated postings");}
        if(!fired)break;
    }
    for(auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}) {
        const auto trial=dir/(phase==storage::ImportPhase::before_commit?"origin-before":"origin-after");std::filesystem::copy_file(base,trial);std::vector<TransferRequest> requests;{auto s=ImportStore::open(trial,"test-password");requests=manual_assignments(s);}
        const auto child=fork();check(child>=0,"fork");if(child==0){try{auto s=ImportStore::open(trial,"test-password");s.observer([&](auto point){if(point==phase)_exit(71);});OperationContext c;s.assign_transfer_batch("assign",requests,c);_exit(72);}catch(...){_exit(73);}}
        int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71,"Transfer crash boundary");auto s=ImportStore::open(trial,"test-password");check_atomic(s);check(s.review_outcome("assign").has_value()==(phase==storage::ImportPhase::after_commit),"Transfer durable outcome");OperationContext c;s.assign_transfer_batch("assign",requests,c);check_atomic(s);
    }
}
void category_recovery(const std::filesystem::path& dir) {
    const auto base=dir/"category-base";const std::vector<imports::Occurrence> ids{{"one",0},{"two",0}};
    {auto s=ImportStore::create(base,"test-password","Recovery",Currency("CAD"),"2025-01-01");
    s.apply_category_change("category",{CategoryAction::create,"expense","Expense",""},0);
    s.create_manual("one",manual());s.accept_all("accept");s.create_manual("two",manual("2.00"));}
    const auto check_atomic=[&](ImportStore& s) {
        const auto first=current_category(s,ids[0]);
        check(first.empty() || first=="Expense","Unexpected category");
        check(current_category(s,ids[1])==first,"Partial category batch");
        check(s.balance().units()==-800,"Category failure changed balance");
    };
    for(const int nth:{1,2,4,8,16,32,64,128,256,512}) {
        const auto trial=dir/("category-fault-"+std::to_string(nth));std::filesystem::copy_file(base,trial);bool fired=false;std::vector<TransferRequest> requests;
        {auto s=ImportStore::open(trial,"test-password");requests=category_requests(s,ids);OperationContext c;
        fault_vfs::arm(nth,nth%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{s.assign_transfer_batch("assign",requests,c);}catch(...){}fired=fault_vfs::fired;fault_vfs::disarm();}
        {auto s=ImportStore::open(trial,"test-password");check_atomic(s);OperationContext c;s.assign_transfer_batch("assign",requests,c);
        check(current_category(s,ids[0])=="Expense","Category fault retry");check_atomic(s);s.verify();
        s.undo_review("undo");check(current_category(s,ids[0]).empty(),"Category fault Undo");check_atomic(s);s.verify();}
        if(!fired)break;
    }
    for(auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}) {
        const auto trial=dir/(phase==storage::ImportPhase::before_commit?"category-before":"category-after");std::filesystem::copy_file(base,trial);std::vector<TransferRequest> requests;
        {auto s=ImportStore::open(trial,"test-password");requests=category_requests(s,ids);}
        const auto child=fork();check(child>=0,"fork");if(child==0){try{auto s=ImportStore::open(trial,"test-password");s.observer([&](auto point){if(point==phase)_exit(71);});OperationContext c;s.assign_transfer_batch("assign",requests,c);_exit(72);}catch(...){_exit(73);}}
        int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71,"Category crash boundary");
        auto s=ImportStore::open(trial,"test-password");check_atomic(s);
        check(current_category(s,ids[0])==(phase==storage::ImportPhase::after_commit?"Expense":""),"Category durable boundary");
        OperationContext c;s.assign_transfer_batch("assign",requests,c);check_atomic(s);s.verify();
    }
}
void manual_rules(const std::filesystem::path& dir) {
    const auto path=dir/"manual-rules";OperationContext context;
    {auto s=ImportStore::create(path,"test-password","Rules",Currency("CAD"),"2025-01-01");if(!s.rules_supported())return;
    const auto id=s.create_manual("manual",manual());check(s.match_saved_rules(id,context).error.empty(),"Manual empty rule inspection");
    s.apply_category_change("category",{CategoryAction::create,"expense","Expense",""},0);
    RuleDefinitionImage rule;rule.identity="rule";rule.label="Manual shop";rule.enabled=true;rule.scope=rules::Scope::transaction;rule.input=rules::InputField::payee;rule.expression="Manual shop";rule.actions.category="expense";rule.actions.payee_template="Must remain manual";
    s.save_rules("rules",{{rule}},s.rule_image().revision,context);
    check(s.match_saved_rules(id,context).error.empty(),"Manual saved rule inspection");
    AccountRuleRequest request;request.account=s.account().identity;request.generation=s.ledger_edit_generation();request.ruleset_revision=s.rule_image().revision;request.catalog_revision=s.category_catalog().revision;
    s.apply_account_rules("apply",request,context);
    check(s.row(id).draft->payee=="Manual shop" && current_category(s,id)=="Expense","Manual rule category and text protection");
    check(s.match_saved_rules(id,context).error.empty(),"Applied manual category re-evaluation");s.verify();}
    {auto s=ImportStore::open(path,"test-password");check(s.match_saved_rules({"manual",0},context).error.empty(),"Manual rules reopen");s.verify();}
}
void deletion_tests(const std::filesystem::path& dir) {
    const auto path=dir/"delete";OperationContext context;
    {auto s=ImportStore::create(path,"test-password","Delete",Currency("CAD"),"2025-01-01");s.create_manual("manual",manual());}
    {auto s=ImportStore::open(path,"test-password");auto request=deletion(s,{{"manual",0}});
    s.edit_transactions("delete",request,context);s.edit_transactions("delete",request,context);
    check(s.current_ledger().empty() && s.balance().units()==0 && s.projected_balance()->units()==0,"Delete reopened manual balance");
    check(!s.transaction_accepted({"manual",0}),"Delete must not accept");s.verify();}
    {auto s=ImportStore::open(path,"test-password");check(s.current_ledger().empty(),"Deletion survives restart");
    s.undo_transaction_edit("restore","delete");check(s.current_ledger().size()==1 && s.balance().units()==-1000,"Delete Undo");s.verify();
    s.accept_all("accept");s.ingest("import","!Type:Bank\nD02/01/2026\nT-2.00\nPFirst\n^\nD03/01/2026\nT-3.00\nPSecond\n^\n",qif::DateOrder::dmy);
    const auto request=deletion(s,{{"manual",0},{"import",0}});s.edit_transactions("mixed",request,context);
    check(s.current_ledger().size()==1 && s.balance().units()==-300,"Mixed removal preserves other imported row");s.verify();
    s.undo_transaction_edit("mixed-undo","mixed");check(s.current_ledger().size()==3 && s.balance().units()==-1500,"Mixed Undo");s.verify();
    auto invalid=deletion(s,{{"manual",0},{"missing",0}});rejects([&]{s.edit_transactions("invalid",invalid,context);});check(s.current_ledger().size()==3,"Invalid selection atomic");
    s.edit_transactions("remove-import",deletion(s,{{"import",0}}),context);s.accept_all("accept-rest");check(!s.transaction_accepted({"import",0}) && s.current_ledger().size()==2 && s.balance().units()==-1300,"Accept skips deleted rows");s.verify();
    s.ingest("again","!Type:Bank\nD02/01/2026\nT-2.00\nPFirst\nMAnother export\n^\n",qif::DateOrder::dmy);check(s.current_ledger().size()==3,"Reimport does not match deleted row");s.verify();}
    {auto s=ImportStore::open(path,"test-password");check(s.current_ledger().size()==3 && s.balance().units()==-1500,"Mixed reopen");}
}
void deletion_recovery(const std::filesystem::path& dir) {
    const auto base=dir/"delete-base";
    {auto s=ImportStore::create(base,"test-password","Recovery",Currency("CAD"),"2025-01-01");s.create_manual("one",manual());s.accept_all("accept");s.create_manual("two",manual("2.00"));}
    for(const int nth:{1,2,4,8,16,32,64,128,256,512}) {
        const auto trial=dir/("delete-fault-"+std::to_string(nth));std::filesystem::copy_file(base,trial);bool fired=false;LedgerSelectionEdit request;
        {auto s=ImportStore::open(trial,"test-password");request=deletion(s,{{"one",0},{"two",0}});OperationContext context;
        fault_vfs::arm(nth,nth%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{s.edit_transactions("remove",request,context);}catch(...){}fired=fault_vfs::fired;fault_vfs::disarm();}
        {auto s=ImportStore::open(trial,"test-password");const auto count=s.current_ledger().size();check(count==0 || count==2,"Partial mixed deletion");
        OperationContext context;s.edit_transactions("remove",request,context);check(s.current_ledger().empty() && s.balance().units()==0,"Delete failure retry");s.verify();
        s.undo_transaction_edit("undo","remove");check(s.current_ledger().size()==2 && s.balance().units()==-800,"Delete failure Undo");s.verify();}
        if(!fired)break;
    }
    for(auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}) {
        const auto trial=dir/(phase==storage::ImportPhase::before_commit?"delete-before":"delete-after");std::filesystem::copy_file(base,trial);LedgerSelectionEdit request;
        {auto s=ImportStore::open(trial,"test-password");request=deletion(s,{{"one",0},{"two",0}});}
        const auto child=fork();check(child>=0,"fork");if(child==0){try{auto s=ImportStore::open(trial,"test-password");s.observer([&](auto point){if(point==phase)_exit(71);});OperationContext context;s.edit_transactions("remove",request,context);_exit(72);}catch(...){_exit(73);}}
        int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71,"Delete crash boundary");
        auto s=ImportStore::open(trial,"test-password");check(s.current_ledger().size()==(phase==storage::ImportPhase::after_commit?0u:2u),"Delete durable boundary");
        OperationContext context;s.edit_transactions("remove",request,context);check(s.current_ledger().empty(),"Delete crash retry");s.verify();
    }
    {auto s=ImportStore::open(base,"test-password");auto request=deletion(s,{{"one",0},{"two",0}});OperationContext context;int writes=0;
    context.progress=[&](auto phase){if(phase=="Deleting selected transactions" && ++writes==2)context.request();};
    rejects([&]{s.edit_transactions("cancel",request,context);});check(writes==2 && s.current_ledger().size()==2 && !s.review_outcome("cancel"),"Cancelled deletion atomic");s.verify();}
}
void create_manual_transfer(const std::filesystem::path& dir) {
    const Currency cad("CAD");
    const auto base=dir/"initial-transfer-base";
    {
        auto store=ImportStore::create(base,"test-password","Checking",cad,"2025-01-01");
        store.create_account(2,"Savings",cad,"2025-01-01");
        store.create_account(3,"Reserve",cad,"2025-01-01");
        store.create_account(4,"Other currency",Currency("USD"),"2025-01-01");
    }
    auto draft=manual();
    draft.transaction=Transaction::manual(Money(-1000,cad),{
        {"","First split",Money(-1200,cad)},{"","",Money(300,cad)},{"","",Money(-100,cad)}
    });
    const std::map<std::size_t,std::int64_t> destinations{{0,2},{1,3}};
    const auto balances=[&](ImportStore& store,bool saved){
        for(const auto [account,units]:std::vector<std::pair<std::int64_t,std::int64_t>>{{1,-1000},{2,1200},{3,-300}}) {
            store.select_account(account);
            check(store.balance()==Money(saved?units:0,cad),"Creation keeps both sides and each signed split atomic");
            check(store.current_ledger().size()==(saved?1u:0u),"Unexpected number of postings");
        }
        store.select_account(1);
    };
    const auto path=dir/"initial-transfer";
    std::filesystem::copy_file(base,path);
    {
        auto store=ImportStore::open(path,"test-password");
        const auto before=store.action_token();
        rejects([&]{store.create_manual("entry",draft,{{0,2},{1,4}});});
        balances(store,false);
        check(store.action_token()==before && !store.manual_outcome("entry"),"Failed destination leaves no partial creation");
        rejects([&]{store.create_manual("entry",draft,{{0,1}});});
        rejects([&]{store.create_manual("entry",manual("-92233720368547758.08"),{{0,2}});});
        balances(store,false);
        const auto id=store.create_manual("entry",draft,destinations);
        store.create_manual("entry",draft,destinations);
        rejects([&]{store.create_manual("entry",draft,{{0,3},{1,2}});});
        balances(store,true);
        const auto links=store.transfers();
        check(links.size()==2 && links[0].memo=="First split" && links[1].memo==draft.memo,"Counterparts use split memo or transaction memo");
        OperationContext context;
        rejects([&]{store.preview_deletion(deletion(store,{id}),context);});
        store.select_account(2);
        rejects([&]{store.preview_deletion(deletion(store,{store.current_ledger().front().identity}),context);});
        balances(store,true);
        store.select_account(3);
        rejects([&]{store.archive_account("archive-destination");});
        const auto history=store.account_change_history(3,0,10,links[1].link.destination.endpoint.entry);
        check(history.actions.size()==1 && history.actions.front().id==id.batch &&
              history.actions.front().members.size()==3 && history.actions.front().balance.change.units==-300,
              "Destination transaction history displays the combined creation and its balance effect");
        const auto preview=store.preview_undo(id.batch,store.action_token());
        check(preview.accounts==std::vector<std::int64_t>{1,2,3} && preview.action.count==3,"One creation action covers all postings");
        store.undo_action("undo-entry",preview);
        check(store.account().identity==3,"Undo from the destination keeps the selected account");
        balances(store,false);
        const auto redo=store.redo_history();
        check(redo.size()==1 && redo.front().id==id.batch,"One Redo restores creation");
        store.redo_action("redo-entry",{store.action_token(),redo.front(),{},{}});
        balances(store,true);
        store.verify();
        test_session::close_reopen(store,path,"test-password");
        balances(store,true);
        store.verify();
    }
    {
        const auto trial=dir/"initial-transfer-overflow";
        std::filesystem::copy_file(base,trial);
        auto store=ImportStore::open(trial,"test-password");
        store.select_account(2);
        store.create_manual("funds",manual("92233720368547758.07"));
        store.select_account(1);
        const auto before=store.action_token();
        rejects([&]{store.create_manual("entry",draft,destinations);});
        check(store.current_ledger().empty() && store.transfers().empty() &&
              store.action_token()==before && !store.manual_outcome("entry"),"Destination overflow rolls back both transfers");
        store.select_account(2);
        check(store.balance()==Money(INT64_MAX,cad),"Destination overflow preserves its prior balance");
        store.verify();
    }
    {
        const auto trial=dir/"initial-transfer-acceptance";
        std::filesystem::copy_file(base,trial);
        auto store=ImportStore::open(trial,"test-password");
        store.create_manual("entry",draft,destinations);
        check(store.accept_all("accept",true).transactions==3,"Acceptance includes both generated counterparts");
        store.undo_action("undo-accept",store.preview_undo("accept",store.action_token()));
        store.undo_action("undo-entry",store.preview_undo("entry",store.action_token()));
        balances(store,false);
        store.redo_action("redo-entry",{store.action_token(),store.redo_history().front(),{},{}});
        store.redo_action("redo-accept",{store.action_token(),store.redo_history().front(),{},{}});
        balances(store,true);
        check(std::ranges::count_if(store.transfers(),[](const auto& link){
            return link.link.origin.endpoint.entry.batch=="redo-entry" &&
                link.link.origin.state==transfers::State::committed &&
                link.link.destination.state==transfers::State::committed;
        })==2,"Acceptance Redo restores the recreated destinations");
        test_session::close_reopen(store,trial,"test-password");
        balances(store,true);store.verify();
    }
    for(const int nth:{1,2,4,8,16,32,64,128,256,512}) {
        const auto trial=dir/("initial-transfer-fault-"+std::to_string(nth));
        std::filesystem::copy_file(base,trial);
        bool fired=false;
        {
            auto store=ImportStore::open(trial,"test-password");
            fault_vfs::arm(nth,nth%2?SQLITE_FULL:SQLITE_IOERR_WRITE);
            try {store.create_manual("entry",draft,destinations);} catch(...) {}
            fired=fault_vfs::fired;fault_vfs::disarm();
        }
        auto store=ImportStore::open(trial,"test-password");
        balances(store,store.manual_outcome("entry"));
        store.create_manual("entry",draft,destinations);
        balances(store,true);store.verify();
        if(!fired)break;
    }
    for(auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}) {
        const bool saved=phase==storage::ImportPhase::after_commit;
        const auto trial=dir/(saved?"initial-transfer-after":"initial-transfer-before");
        std::filesystem::copy_file(base,trial);
        const auto child=fork();check(child>=0,"fork");
        if(child==0) {
            try {
                auto store=ImportStore::open(trial,"test-password");
                store.observer([&](auto point){if(point==phase)_exit(71);});
                store.create_manual("entry",draft,destinations);_exit(72);
            } catch(...) {_exit(73);}
        }
        int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71,"Creation crash boundary");
        auto store=ImportStore::open(trial,"test-password");
        check(store.manual_outcome("entry")==saved,"Creation receipt follows the commit boundary");
        balances(store,saved);
        store.create_manual("entry",draft,destinations);
        balances(store,true);store.verify();
    }
}
void recovery(const std::filesystem::path& dir) {
    const auto base=dir/"base";
    {auto s=ImportStore::create(base,"test-password","Recovery",Currency("CAD"),"2025-01-01");}
    for(const int nth:{1,2,4,8,16,32,64,128,256,512}){const auto trial=dir/("fault-"+std::to_string(nth));std::filesystem::copy_file(base,trial);bool fired=false;
        {auto s=ImportStore::open(trial,"test-password");fault_vfs::arm(nth,nth%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{s.create_manual("entry",manual());}catch(...){}fired=fault_vfs::fired;fault_vfs::disarm();}
        {auto s=ImportStore::open(trial,"test-password");check(s.current_ledger().size()<=1,"Partial creation");s.create_manual("entry",manual());check(s.current_ledger().size()==1 && s.balance().units()==-1000,"Creation retry");s.verify();}
        if(!fired)break;
    }
    for(auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}){
        const auto trial=dir/(phase==storage::ImportPhase::before_commit?"before":"after");std::filesystem::copy_file(base,trial);
        const auto child=fork();check(child>=0,"fork");if(child==0){try{auto s=ImportStore::open(trial,"test-password");s.observer([&](auto point){if(point==phase)_exit(71);});s.create_manual("entry",manual());_exit(72);}catch(...){_exit(73);}}
        int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71,"Crash boundary");
        auto s=ImportStore::open(trial,"test-password");check(s.current_ledger().size()==(phase==storage::ImportPhase::after_commit?1u:0u),"Durable boundary");s.create_manual("entry",manual());check(s.current_ledger().size()==1,"Crash retry");s.verify();
    }
}
int main(int argc,char** argv){
    const auto dir=std::filesystem::canonical(std::filesystem::temp_directory_path())/("ispentit-manual-"+std::to_string(getpid()));std::filesystem::create_directory(dir);const auto path=dir/"test.ispentit";
    try {
        if(argc==2 && std::string_view(argv[1])=="initial_transfer"){
            fault_vfs::install();create_manual_transfer(dir);std::filesystem::remove_all(dir);return 0;
        }
        if(argc==2 && std::string_view(argv[1])=="acceptance_redo_after_transfer_undo"){
            redo_acceptance_after_transfer_undo(dir);std::filesystem::remove_all(dir);return 0;
        }
        if(argc==2 && std::string_view(argv[1])=="undo_after_transfer"){
            undo_manual_after_transfer_assignment(dir);std::filesystem::remove_all(dir);return 0;
        }
        if(argc==2 && std::string_view(argv[1])=="broken_review_link"){
            review_reopens_broken_manual_pair(dir);std::filesystem::remove_all(dir);return 0;
        }
        fault_vfs::install();create_manual_transfer(dir);origin_transfers(dir);new_transfer_date(dir);edit_manual_transfer(dir);origin_import_undo(dir);origin_splits(dir);origin_recovery(dir);category_tests(dir);category_recovery(dir);manual_rules(dir);deletion_tests(dir);deletion_recovery(dir);
        {auto s=ImportStore::create(path,"test-password","Checking",Currency("CAD"),"2025-01-01");
        const auto id=s.create_manual("manual-one",manual());check(id.batch=="manual-one","Identity");
        check(s.balance().units()==-1000,"Balance");check(!s.row(id).draft->transaction.original_imported_amount(),"No invented original");check(!s.imported_original(id),"No imported original");check(s.undoable_imports().empty(),"Manual is not an import");
        s.create_manual("manual-one",manual());check(s.current_ledger().size()==1,"Retry duplicates entry");rejects([&]{s.create_manual("manual-one",manual("-11.00"));});s.verify();}
        {auto s=ImportStore::open(path,"test-password");check(s.current_ledger().size()==1,"Reopen");
        auto b=s.ingest("bank","!Type:Bank\nD01/01/2026\nT-10.00\nPBank shop\n^\n",qif::DateOrder::dmy);
        check(s.current_ledger().size()==2,"Manual must not auto-match");
        const auto sheet=s.review_sheet();const auto q=std::find_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& q){return q.kind==ReviewKind::same;});check(q!=sheet.questions.end(),"Manual match suggestion");
        ReviewAnswer a;a.generation=sheet.generation;a.question=q->key;a.action=ReviewAction::merge;a.selected={{"manual-one",0},{"bank",0}};a.survivor=imports::Occurrence{"manual-one",0};s.answer_review("match",a);
        check(s.current_ledger().size()==1 && s.balance().units()==-1000,"Merge counts once");check(s.current_ledger()[0].draft.memo=="My note","Merge preserves notes");check(s.imported_original({"manual-one",0})==imports::Occurrence{"bank",0},"Attached original");s.verify();
        s.undo_review("undo-match");check(s.current_ledger().size()==2 && !s.imported_original({"manual-one",0}),"Merge Undo");s.verify();
        a.generation=s.review_sheet().generation;s.answer_review("match-again",a);s.accept_all("accept");s.verify();
        s.ingest("bank-again","!Type:Bank\nD01/01/2026\nT-10.00\nPBank shop\nMSecond export\n^\n",qif::DateOrder::dmy);
        check(s.current_ledger().size()==1,"Attached reimport recognition");s.verify();}
        {auto s=ImportStore::open(path,"test-password");check(s.balance().units()==-1000,"Accepted reopen");
        s.create_manual("cancel",manual("0.00"));const auto gen=s.ledger_edit_generation();s.undo_manual("cancel",gen);s.undo_manual("cancel",gen);check(s.current_ledger().size()==1,"Creation Undo and retry");s.verify();
        s.create_manual("stale",manual("1.00"));const auto stale=s.ledger_edit_generation();s.create_manual("later",manual("2.00"));rejects([&]{s.undo_manual("stale",stale);});s.verify();}
        {const auto extra=dir/"edits";auto s=ImportStore::create(extra,"test-password","Edits",Currency("CAD"),"2025-01-01");
        s.create_manual("editing",manual());const auto id=imports::Occurrence{"editing",0};auto edit=*s.row(id).draft;edit.date="2026-02-02";edit.payee="Changed manually";
        edit.transaction=Transaction::manual(Money::parse("-12.00",Currency("CAD")),{{"","Debit",Money::parse("-15.00",Currency("CAD"))},{"","Refund",Money::parse("3.00",Currency("CAD"))}});
        s.edit_transaction("edit",id,s.batches().front().revision,{},edit);check(s.balance().units()==-1200,"Signed manual splits");s.verify();
        s.undo_transaction_edit("undo-edit","edit");check(s.balance().units()==-1000 && s.row(id).draft->date=="2026-01-01","Manual edit Undo");s.verify();
        s.accept_all("accept-manual");auto entry=s.committed_entry(id);edit=entry.current.draft;edit.date="2026-03-03";
        s.edit_transaction("accepted-edit",id,s.batches().front().revision,entry.token,edit);s.verify();s.undo_transaction_edit("accepted-undo","accepted-edit");s.verify();
        s.create_manual("discardable",manual("5.00"));rejects([&]{s.rollback_account("blocked-discard",s.rollback_review().token);});test_session::close_reopen(s,extra,"test-password");const auto review=s.rollback_review();s.rollback_account("discard",review.token);check(s.current_ledger().size()==1 && s.balance().units()==-1000,"Account discard preserves accepted manual work");s.verify();
        auto bad=manual();bad.date="2026-02-30";rejects([&]{s.create_manual("bad-date",bad);});
        rejects([&]{auto invalid=manual();invalid.transaction=Transaction::manual(Money(1,Currency("CAD")),{{"","",Money(2,Currency("CAD"))}});s.create_manual("bad-splits",invalid);});
        s.observer([](auto phase){if(phase==storage::ImportPhase::after_commit)throw std::runtime_error("lost acknowledgement");});
        rejects([&]{s.create_manual("ack",manual());});s.observer({});check(s.manual_outcome("ack"),"Durable acknowledgement lookup");s.create_manual("ack",manual());s.verify();}
        {auto s=ImportStore::create(dir/"corrected-match","test-password","Matching",Currency("CAD"),"2025-01-01");
        s.apply_category_change("category",{CategoryAction::create,"expense","Expense",""},0);
        auto entry=manual();auto allocations=entry.transaction.allocations();allocations[0].category="Expense";allocations[0].category_binding=CategoryBinding{"expense",s.category_catalog().revision};entry.transaction=Transaction::manual(entry.transaction.effective_total(),allocations);
        const auto id=s.create_manual("manual",entry);s.verify();auto changed=*s.row(id).draft;changed.date="2026-02-02";allocations=changed.transaction.allocations();allocations[0].amount=Money(-1200,Currency("CAD"));changed.transaction=Transaction::manual(allocations[0].amount,allocations);
        s.edit_transaction("change",id,s.batches().front().revision,{},changed);
        s.ingest("wrong-date","!Type:Bank\nD01/01/2026\nT-12.00\nPOther\n^\n",qif::DateOrder::dmy);
        s.ingest("wrong-amount","!Type:Bank\nD02/02/2026\nT-13.00\nPOther\n^\n",qif::DateOrder::dmy);
        check(s.review_sheet().questions.empty(),"Manual suggestions require current date and amount");
        s.ingest("bank","!Type:Bank\nD02/02/2026\nT-12.00\nPBank\n^\n",qif::DateOrder::dmy);
        const auto sheet=s.review_sheet();const auto q=std::find_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& q){return q.kind==ReviewKind::same;});check(q!=sheet.questions.end(),"Corrected manual match");
        ReviewAnswer a;a.generation=sheet.generation;a.question=q->key;a.action=ReviewAction::merge;a.selected={id,{"bank",0}};a.survivor=id;s.answer_review("merge",a);s.accept_all("accept");s.verify();
        check(s.committed_entry(id).current.draft.transaction.allocations()[0].category_binding->identity=="expense","Category retained by Merge");
        s.ingest("again","!Type:Bank\nD02/02/2026\nT-12.00\nPBank\nMAnother export\n^\n",qif::DateOrder::dmy);check(s.current_ledger().size()==3,"Corrected manual reimport");s.verify();}
        {auto s=ImportStore::create(dir/"ambiguous","test-password","Ambiguous",Currency("CAD"),"2025-01-01");
        s.ingest("bank","!Type:Bank\nD01/01/2026\nT-10.00\nPBank\n^\n",qif::DateOrder::dmy);s.accept_all("accept-bank");s.create_manual("first",manual());s.create_manual("second",manual());
        ReviewAnswer a;a.generation=s.review_sheet().generation;a.question="selected";a.action=ReviewAction::merge;a.selected={{"bank",0},{"first",0},{"second",0}};a.survivor=imports::Occurrence{"bank",0};
        rejects([&]{s.answer_review("wrong-survivor",a);});check(s.current_ledger().size()==3,"Ambiguous Merge rejection is atomic");
        a.survivor=imports::Occurrence{"first",0};s.answer_review("manual-survivor",a);check(s.current_ledger().size()==1 && s.current_ledger()[0].identity.batch=="first","Chosen manual survivor");s.verify();
        s.undo_review("undo-ambiguous");check(s.current_ledger().size()==3,"Ambiguous Merge Undo");s.verify();}
        recovery(dir);
        std::filesystem::remove_all(dir);std::cout<<"manual transaction checks passed\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';std::filesystem::remove_all(dir);return 1;}
}
