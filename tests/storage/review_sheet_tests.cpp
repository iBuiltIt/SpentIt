#include "session_test_helpers.hpp"
#include <ispentit/import_store.hpp>
#include <ispentit/diagnostics.hpp>
#include <filesystem>
#include <iostream>
#include <unistd.h>
#include "fault_vfs.hpp"
#include <sys/wait.h>
#include <fstream>
#include <chrono>
#include <set>
using namespace ispentit;
using namespace ispentit::app;
using ispentit::storage::ImportStore;
void check(bool value,const char* why){if(std::getenv("ISPENTIT_TEST_TRACE"))std::cerr<<why<<"\n";if(!value)throw std::runtime_error(why);}
std::string source(std::string payee,std::string amount="-10.00",std::string memo="") {return "!Type:Bank\nD01/01/2026\nT"+amount+"\nP"+payee+"\nM"+memo+"\n^\n";}
void answer(ImportStore& store,std::string op,ReviewAction action,std::vector<imports::Occurrence> selected={},std::optional<imports::Occurrence> keep={}){
    const auto sheet=store.review_sheet();const auto kind=action==ReviewAction::merge || action==ReviewAction::separate?ReviewKind::same:ReviewKind::link;
    const auto it=std::find_if(sheet.questions.begin(),sheet.questions.end(),[&](const auto& q){return q.kind==kind;});check(it!=sheet.questions.end(),"Missing question");
    ReviewAnswer a;a.generation=sheet.generation;a.question=it->key;a.action=action;a.selected=std::move(selected);a.survivor=keep;
    store.answer_review(op,a);
}
std::vector<ReviewAnswer> batch_answers(ImportStore& store) {
    const auto sheet=store.review_sheet();std::vector<ReviewAnswer> answers;
    for(const auto& q:sheet.questions)if(q.kind==ReviewKind::same){ReviewAnswer a;a.generation=sheet.generation;a.question=q.key;a.action=ReviewAction::merge;for(const auto& row:q.rows)a.selected.push_back(row.identity);a.survivor=q.rows.front().identity;answers.push_back(std::move(a));}
    return answers;
}
std::vector<TransferRequest> assignment_requests(ImportStore& s) {
    std::vector<TransferRequest> out;
    for(std::size_t i=0;i<3;++i){
        const auto row=s.row({"out",i});const auto& a=row.draft->transaction.allocations().front();
        TransferRequest r{};r.action=TransferAction::retarget;r.mode=1;r.link="assigned-"+std::to_string(i);r.kept=r.link+"-kept";r.expected_sequence=s.transfer_sequence();
        r.left=transfers::AllocationFact{{1,{"out",i},a.identity},a.amount,row.draft->date,transfers::State::draft,true,false,false};
        r.generated=transfers::Endpoint{2,{"~transfer-assigned-"+std::to_string(i),0},"generated"};r.generated_currency=Currency("CAD").definition_id();r.payee=row.draft->payee;r.memo=row.draft->memo;
        for(const auto& b:s.batches())if(b.id=="out")r.batch_revision=b.revision;
        out.push_back(r);
    }
    return out;
}
void assignment_setup(ImportStore& s) {
    const Currency cad("CAD");s.opening(0,"2026-01-01",Money(0,cad));s.create_account(2,"Wise",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));s.select_account(1);
    s.ingest("out","!Type:Bank\nD01/01/2026\nT-500\nPOne\n^\nD01/01/2026\nT-1867.21\nPTwo\n^\nD12/06/2026\nT-1889.18\nPThree\n^\n",qif::DateOrder::dmy);
}
void assignment_check(ImportStore& s,bool assigned) {
    s.select_account(1);check(s.balance().units()==-425639 && s.current_ledger().size()==3,"Origin rows and balance preserved");
    s.select_account(2);if(s.balance().units()!=(assigned?425639:0) || s.current_ledger().size()!=(assigned?3:0))throw std::runtime_error("Destination assigned="+std::to_string(assigned)+" balance="+std::to_string(s.balance().units())+" rows="+std::to_string(s.current_ledger().size()));
    s.select_account(1);s.verify();
}
void assignment_tests(const std::filesystem::path& dir) {
    const auto path=dir/"assignments";const Currency cad("CAD");
    {auto s=ImportStore::create(path,"test","Checking",cad,"2026-01-01");assignment_setup(s);const auto requests=assignment_requests(s);
    for(int mode=0;mode<7;++mode){auto bad=requests;OperationContext c;
        if(mode==0)bad[2].batch_revision++;
        if(mode==1)bad[2].left->amount=Money(-1,cad);
        if(mode==2)bad.push_back(bad.front());
        if(mode==3)bad[2].generated_currency=Currency("USD").definition_id();
        if(mode==4)c.request();
        if(mode==5){int n=0;c.progress=[&,n](std::string_view phase)mutable{if(phase=="Assigning transfers" && ++n==2)c.request();};}
        if(mode==6)s.observer([&](auto phase){if(phase==storage::ImportPhase::before_commit)c.request();});
        bool refused=false;try{s.assign_transfer_batch("bad-"+std::to_string(mode),bad,c);}catch(const std::exception&){refused=true;}s.observer({});
        check(refused && !s.review_outcome("bad-"+std::to_string(mode)),"Failed batch has no receipt");assignment_check(s,false);
    }
    OperationContext c;s.assign_transfer_batch("assign",requests,c);s.assign_transfer_batch("assign",requests,c);assignment_check(s,true);
    auto changed=requests;changed[0].memo="changed";bool refused=false;try{s.assign_transfer_batch("assign",changed,c);}catch(const std::exception&){refused=true;}check(refused,"Changed retry refused");
    const auto links=s.transfers();check(links.size()==3,"Three separate links");for(const auto& v:links){check(v.link.destination.amount==-v.link.origin.amount && v.link.destination.date==v.link.origin.date,"Exact opposite amount and same date");}
    s.select_account(2);imports::Occurrence created;
    for(const auto& row:s.current_ledger())if(row.identity.batch.starts_with("~transfer-")){created=row.identity;break;}
    check(!created.batch.empty(),"The created transfer entry is in the other account");
    bool createdRefused=false;std::string createdMessage;
    try{OperationContext rejected;s.assign_categories("generated-category",{s.account().identity,s.ledger_edit_generation(),"",{{created,{}}}},rejected);}catch(const std::exception& error){createdRefused=true;createdMessage=error.what();}
    check(createdRefused && createdMessage=="Nothing was changed. This entry was created for the transfer. Change the category on the original transaction in the other account, and this entry will be removed." && !s.review_outcome("generated-category"),"Changing the created entry explains where to choose the category");
    assignment_check(s,true);
    auto retarget=requests;for(auto& r:retarget){r.expected_sequence=s.transfer_sequence();r.kept+="-retarget";r.generated->entry.batch+="-retarget";}
    OperationContext replace;s.assign_transfer_batch("retarget",retarget,replace);assignment_check(s,true);s.undo_review("undo-retarget");assignment_check(s,true);
    check(s.can_undo_transfer_assignment(),"Undo retains preceding assignment group");
    s.backup_to(dir/"assignment-backup","test");}
    {auto s=ImportStore::open(dir/"assignment-backup","test");check(s.can_undo_transfer_assignment(),"Restored backup retains group Undo");s.undo_review("undo-backup");assignment_check(s,false);}
    {auto s=ImportStore::open(path,"test");check(s.can_undo_transfer_assignment(),"Reopen retains group Undo");s.undo_review("undo");s.undo_review("undo");assignment_check(s,false);
    auto next=assignment_requests(s);for(auto& r:next){r.link+="-again";r.generated->entry.batch+="-again";}OperationContext c;s.assign_transfer_batch("again",next,c);s.ingest("later",source("Later","-1"),qif::DateOrder::dmy);check(!s.can_undo_transfer_assignment(),"Later mutation blocks group Undo");bool refused=false;try{s.undo_review("stale");}catch(const std::exception&){refused=true;}check(refused,"Stale Undo refused");s.verify();}
    // Ordinary categorisation can include a row awaiting duplicate review, but
    // must not resolve that decision or accept it as a side effect.
    const auto mixed=dir/"category-mixed";
    {auto s=ImportStore::create(mixed,"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));
        s.apply_category_change("category",{CategoryAction::create,"food","Food",{},CategoryKind::leaf},0);
        s.ingest("accepted",source("First"),qif::DateOrder::dmy);s.accept_all("accept",true);
        s.ingest("pending",source("Second"),qif::DateOrder::dmy);
        check(s.row({"pending",0}).decision.disposition==imports::Disposition::unresolved,"Fixture awaits duplicate review");
        std::vector<TransferRequest> requests;
        for(const auto& id:{imports::Occurrence{"accepted",0},imports::Occurrence{"pending",0}}){
            const auto row=s.row(id);const auto& a=row.draft->transaction.allocations().front();TransferRequest r{};
            r.action=TransferAction::retarget;r.mode=0;r.link="category-"+id.batch;r.kept=r.link+"-kept";r.expected_sequence=s.transfer_sequence();r.category_id="food";r.category_path="Food";
            r.left=transfers::AllocationFact{{1,id,a.identity},a.amount,row.draft->date,s.transaction_accepted(id)?transfers::State::committed:transfers::State::draft,true,false,false};
            for(const auto& b:s.batches())if(b.id==id.batch)r.batch_revision=b.revision;requests.push_back(r);
        }
        const auto check_duplicate=[&](bool assigned){
            const auto sheet=s.review_sheet();
            check(sheet.questions.size()==1 && sheet.questions.front().kind==ReviewKind::same &&
                  sheet.questions.front().rows.size()==2,"The same two rows still need duplicate review");
            for(const auto& row:sheet.questions.front().rows)
                check(row.draft.transaction.allocations().front().category==(assigned?"Food":""),
                      "Duplicate review shows the current categories");
        };
        check_duplicate(false);
        OperationContext cancelled;s.observer([&](auto phase){if(phase==storage::ImportPhase::before_commit)cancelled.request();});
        bool refused=false;try{s.assign_transfer_batch("cancel-category",requests,cancelled);}catch(const std::exception&){refused=true;}s.observer({});
        check(refused && !s.review_outcome("cancel-category"),"Cancelled category batch rolls back");
        check_duplicate(false);
        check(s.committed_entry({"accepted",0}).current.draft.transaction.allocations().front().category.empty() && s.row({"pending",0}).draft->transaction.allocations().front().category.empty(),"Both categories unchanged after rollback");
        OperationContext c;s.assign_transfer_batch("category-change",requests,c);s.assign_transfer_batch("category-change",requests,c);
        check_duplicate(true);
        check(s.committed_entry({"accepted",0}).current.draft.transaction.allocations().front().category=="Food" && s.row({"pending",0}).draft->transaction.allocations().front().category=="Food","Both categories saved");
        check(!s.transaction_accepted({"pending",0}) && s.row({"pending",0}).decision.disposition==imports::Disposition::unresolved,"Category change preserves unresolved new status");s.verify();
    }
    {auto s=ImportStore::open(mixed,"test");s.undo_review("undo-category");check(s.row({"pending",0}).decision.disposition==imports::Disposition::unresolved,"Undo preserves unresolved status");check(s.committed_entry({"accepted",0}).current.draft.transaction.allocations().front().category.empty() && s.row({"pending",0}).draft->transaction.allocations().front().category.empty(),"Reopened group Undo restores categories");s.verify();}
    std::cout<<"Transfer assignment tests passed\n";
}
std::vector<TransferRequest> release_requests(ImportStore& s) {
    auto requests=assignment_requests(s);
    for(auto& r:requests){r.mode=0;r.generated.reset();r.generated_currency.clear();r.left->state=s.transaction_accepted(r.left->endpoint.entry)?transfers::State::committed:transfers::State::draft;
        for(const auto& b:s.batches())if(b.id==r.left->endpoint.entry.batch)r.batch_revision=b.revision;
    }
    return requests;
}
void release_tests(const std::filesystem::path& dir) {
    const Currency cad("CAD");
    for(int mode=0;mode<6;++mode){std::cout<<"Release mode "<<mode<<std::endl;const auto path=dir/("release-"+std::to_string(mode));
        {auto s=ImportStore::create(path,"test","Checking",cad,"2026-01-01");assignment_setup(s);
        if(mode>=4){
            if(!s.rules_supported())continue;
            s.apply_category_change("rule-category",{CategoryAction::create,"ruled","Ruled",{},CategoryKind::leaf},0);
            RuleDefinitionImage rule;rule.identity="classify";rule.label="Classify";rule.expression=".*";rule.actions.category="ruled";
            OperationContext save;s.save_rules("save-rule",{{rule}},0,save);OperationContext preview;const auto p=s.preview_pending_rules({"out",0,{},false},preview);
            OperationContext apply;s.apply_pending_rules("apply-rule",{p.batch,p.batch_revision,p.ruleset_revision,p.catalog_revision,p.replace_manual},apply);
        }
        if(mode==2)s.apply_category_change("create-food",{CategoryAction::create,"food","Food",{},CategoryKind::leaf},0);
        auto requests=assignment_requests(s);if(mode==2)requests.resize(2);OperationContext assign;s.assign_transfer_batch("assign",requests,assign);
        if(mode==3){
            s.select_account(2);s.ingest("bank",source("Independent receipt","500.00"),qif::DateOrder::dmy);const auto row=s.row({"bank",0});const auto a=row.draft->transaction.allocations().front();s.select_account(1);
            auto link=requests.front();link.action=TransferAction::merge;link.mode=0;link.generated.reset();link.generated_currency.clear();link.expected_sequence=s.transfer_sequence();link.kept="bank-kept";
            link.right=transfers::AllocationFact{{2,{"bank",0},a.identity},a.amount,row.draft->date,transfers::State::draft,true,false,false};s.apply_transfer("bank-link",link);
        }
        if(mode==1 || mode==5)s.accept_all("accept",true);
        auto release=release_requests(s);if(mode==2)for(auto& r:release){r.category_id="food";r.category_path="Food";}
        for(int failure=0;failure<4;++failure){auto bad=release;OperationContext c;
            if(failure==0)bad.back().batch_revision++;
            if(failure==1)bad.back().category_id="missing";
            if(failure==2){int count=0;c.progress=[&,count](std::string_view phase)mutable{if(phase=="Assigning transfers" && ++count==2)c.request();};}
            if(failure==3)s.observer([&](auto phase){if(phase==storage::ImportPhase::before_commit)c.request();});
            bool refused=false;try{s.assign_transfer_batch("bad-release-"+std::to_string(failure),bad,c);}catch(const std::exception&){refused=true;}s.observer({});check(refused && !s.review_outcome("bad-release-"+std::to_string(failure)),"Release rejects whole invalid/cancelled batch");s.verify();
        }
        OperationContext c;s.assign_transfer_batch("release",release,c);s.assign_transfer_batch("release",release,c);
        check(s.balance().units()==-425639,"Release preserves origin total");for(std::size_t i=0;i<3;++i){for(const auto& v:s.transfers())check(v.link.unresolved || v.link.origin.state==transfers::State::removed || v.link.origin.endpoint.entry!=imports::Occurrence{"out",i},"Release ends relationship");const auto draft=(mode==1 || mode==5)?s.committed_entry({"out",i}).current.draft:*s.row({"out",i}).draft;check(draft.transaction.allocations().front().category==(mode==2?"Food":""),"Release assigns selected ordinary category");}
        if(mode==0){
            auto reassign=assignment_requests(s);for(auto& r:reassign){r.link+="-again";r.generated->entry.batch+="-again";}
            OperationContext a;s.assign_transfer_batch("reassign",reassign,a);auto again=release_requests(s);for(auto& r:again)r.link+="-again";
            OperationContext b;s.assign_transfer_batch("release-again",again,b);s.undo_review("undo-release-again");s.undo_review("undo-reassign");s.verify();
        }
        s.select_account(2);check(s.balance().units()==((mode==1 || mode==5)?425639:mode==3?50000:0),"Only uncommitted generated counterparts removed");s.select_account(1);s.verify();s.backup_to(dir/("release-backup-"+std::to_string(mode)),"test");}
        for(const auto& file:{path,dir/("release-backup-"+std::to_string(mode))}){auto s=ImportStore::open(file,"test");check(s.can_undo_transfer_assignment(),"Release Undo survives reopen");s.undo_review("undo-release");s.verify();if(mode>=4){s.select_account(1);const auto restored=mode==5?s.committed_entry({"out",0}).current.draft:*s.row({"out",0}).draft;check(restored.transaction.allocations().front().category_rule.has_value(),"Undo restores rule provenance");}s.select_account(2);check(s.balance().units()==(mode==2?236721:425639),"One Undo restores release counterparts");}
    }
    std::cout<<"Transfer release tests passed\n";
}
void assignment_faults(const std::filesystem::path& dir) {
    fault_vfs::install();const Currency cad("CAD");
    for(int mode=0;mode<6;++mode){const auto base=dir/("assignment-base-"+std::to_string(mode));std::vector<TransferRequest> requests;
        const bool category=mode>=4, single_new=mode==5;
        CategorySelection categories;
        {
            auto s=ImportStore::create(base,"test","Checking",cad,"2026-01-01");assignment_setup(s);
            if(category){
                s.apply_category_change("create-food",{CategoryAction::create,"food","Food",{},CategoryKind::leaf},0);
                s.accept_all("accept");
                s.ingest("new",source("Payment"),qif::DateOrder::dmy);
                categories={1,s.ledger_edit_generation(),"food",{{{"new",0},{}}}};
                if(!single_new)categories.selected.push_back({{"out",0},{}});
            }else{
                requests=assignment_requests(s);
                if(mode){OperationContext c;s.assign_transfer_batch("assign",requests,c);}
                if(mode>=2){requests=release_requests(s);if(mode==3){OperationContext c;s.assign_transfer_batch("release",requests,c);}}
            }
        }
        const auto apply=[&](ImportStore& s){
            OperationContext c;
            if(category){(void)s.review_sheet();s.assign_categories("operation",categories,c);}
            else if(mode==1 || mode==3)s.undo_review("operation");
            else s.assign_transfer_batch("operation",requests,c);
        };
        const auto verify=[&](ImportStore& s,bool complete){
            if(!category){assignment_check(s,(mode==0 || mode==3)?complete:!complete);return;}
            const auto sheet=s.review_sheet();
            check(sheet.generation==s.ledger_edit_generation() && sheet.can_undo==complete &&
                  sheet.questions.empty() && s.acceptance_review().transactions==1,"Review agrees with the durable edit");
            const auto rows=s.current_ledger();
            check(rows.size()==4 && s.balance()==Money(-426639,cad),"Category assignment preserves the balance");
            for(const auto& row:rows){
                const auto& part=row.draft.transaction.allocations().front();
                const bool assigned=complete && row.identity.ordinal==0 && (!single_new || row.identity.batch=="new");
                check(part.category==(assigned?"Food":"") && part.category_binding.has_value()==assigned &&
                      row.committed==(row.identity.batch=="out"),"Only selected categories change");
            }
            s.verify();
        };
        const int positions = fault_vfs::sweep(2000, [&](int nth) {const auto trial=dir/"assignment-trial";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);bool fired;
            {
                auto s=ImportStore::open(trial,"test");
                fault_vfs::arm(nth,nth%2?SQLITE_FULL:SQLITE_IOERR_WRITE);
                try{apply(s);}catch(...){if(!fault_vfs::fired)throw;}
                fired=fault_vfs::fired;fault_vfs::disarm();
                if(category)verify(s,s.review_outcome("operation").has_value());
            }
            {auto s=ImportStore::open(trial,"test");const bool complete=s.review_outcome("operation").has_value();verify(s,complete);if(!complete)apply(s);verify(s,true);}
            return fired;
        });
        check(positions>0,"Fault sweep completed");std::cout<<"Transfer assignment fault mode "<<mode<<": "<<positions<<" positions"<<std::endl;
        for(const auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}){
            const auto trial=dir/"assignment-crash";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);
            const auto child=fork();check(child>=0,"fork");if(child==0){try{auto s=ImportStore::open(trial,"test");s.observer([&](auto p){if(p==phase)_exit(71);});apply(s);_exit(72);}catch(...){_exit(73);}}
            int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71,"Assignment crash boundary reached");
            auto s=ImportStore::open(trial,"test");const bool complete=phase==storage::ImportPhase::after_commit;check(s.review_outcome("operation").has_value()==complete,"Assignment durable boundary");verify(s,complete);if(!complete)apply(s);verify(s,true);
        }
    }
}
void batch_tests(const std::filesystem::path& dir) {
    const Currency cad("CAD");const auto path=dir/"batch";
    {
        auto s=ImportStore::create(path,"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));
        s.ingest("a",source("A")+source("A","-20.00").substr(11),qif::DateOrder::dmy);s.accept_all("accepted");
        s.ingest("b",source("B")+source("B","-20.00").substr(11),qif::DateOrder::dmy);
        auto answers=batch_answers(s);check(answers.size()==2,"Two independent groups");
        for(int mode=0;mode<6;++mode){auto bad=answers;OperationContext c;
            if(mode==0)bad[1].generation--;
            if(mode==1)bad[1].selected={{"absent",0},{"absent",1}};
            if(mode==2)bad.push_back(bad[0]);
            if(mode==3)bad[1].action=ReviewAction::link;
            if(mode==4)c.request();
            if(mode==5){int count=0;c.progress=[&,count](std::string_view phase) mutable {if(phase=="Merging selected matches" && ++count==2)c.request();};}
            bool refused=false;try{s.merge_review_batch("bad-"+std::to_string(mode),bad,c);}catch(const std::exception&){refused=true;}
            check(refused,"Invalid or cancelled batch refused");check(s.current_ledger().size()==4 && s.balance().units()==-6000,"No partial batch write");check(!s.review_outcome("bad-"+std::to_string(mode)),"No failed batch receipt");s.verify();
        }
        OperationContext cancelled;s.observer([&](auto phase){if(phase==storage::ImportPhase::before_commit)cancelled.request();});bool stopped=false;try{s.merge_review_batch("cancel-boundary",answers,cancelled);}catch(const OperationCancelled&){stopped=true;}s.observer({});check(stopped && !s.review_outcome("cancel-boundary"),"Cancellation at final boundary rolls back");s.verify();
        OperationContext c;s.merge_review_batch("batch",answers,c);s.merge_review_batch("batch",answers,c);check(s.current_ledger().size()==2 && s.balance().units()==-3000,"Atomic batch and retry exact balance");
        auto different=answers;different[0].survivor=imports::Occurrence{"b",0};bool refused=false;try{s.merge_review_batch("batch",different,c);}catch(const std::exception&){refused=true;}check(refused,"Changed retry refused");s.verify();s.backup_to(dir/"batch-backup","test");
    }
    {auto s=ImportStore::open(dir/"batch-backup","test");s.verify();check(s.review_sheet().can_undo,"Batch Undo retained in backup");s.undo_review("restored-undo");check(s.balance().units()==-6000,"Backup Undo restores exact balance");s.verify();OperationContext c;s.merge_review_batch("again",batch_answers(s),c);s.ingest("alternative",source("B")+source("B","-20.00").substr(11),qif::DateOrder::dmy);check(s.current_ledger().size()==2,"Batch retains alternative-source recognition");s.verify();}
    {auto s=ImportStore::open(path,"test");check(s.review_sheet().questions.empty(),"Batch survives reopen");s.undo_review("undo-batch");s.undo_review("undo-batch");check(s.review_sheet().questions.size()==2 && s.balance().units()==-6000,"One Undo restores whole batch");s.verify();
        // Both committed losers and pending rows are restored together.
        s.accept_all("accept-more",true);s.ingest("c",source("C")+source("C","-20.00").substr(11),qif::DateOrder::dmy);
        auto answers=batch_answers(s);OperationContext context;s.merge_review_batch("committed-batch",answers,context);check(s.balance().units()==-3000,"Multiple accepted survivor choices");s.verify();s.undo_review("undo-committed-batch");check(s.balance().units()==-9000,"Accepted and pending rows restored");s.verify();
        s.ingest("barrier",source("Unrelated","-99.00"),qif::DateOrder::dmy);answers=batch_answers(s);OperationContext next;s.merge_review_batch("after-barrier",answers,next);s.undo_review("undo-after-barrier");check(!s.review_sheet().can_undo,"Batch Undo preserves earlier mutation barrier");s.verify();
    }
    {
        auto s=ImportStore::create(dir/"multi-account-batch","test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));s.create_account(2,"Savings",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));
        for(int account=1;account<=2;++account){s.select_account(account);s.ingest("a"+std::to_string(account),source("A")+source("A").substr(11),qif::DateOrder::dmy);s.ingest("b"+std::to_string(account),source("B")+source("B").substr(11),qif::DateOrder::dmy);}
        auto answers=batch_answers(s);check(answers.size()==2,"Two account groups");for(auto& a:answers)a.selected.resize(2);
        OperationContext c;s.merge_review_batch("partial",answers,c);check(s.account().identity==2,"Account selection preserved");for(int account=1;account<=2;++account){s.select_account(account);check(s.balance().units()==-3000,"Partial group preserves unmatched postings");}check(s.review_sheet().questions.size()==2,"Two remainder pairs");s.verify();s.undo_review("undo-partial");for(int account=1;account<=2;++account){s.select_account(account);check(s.balance().units()==-4000,"Cross-account Undo");}s.verify();
    }
    {
        auto s=ImportStore::create(dir/"protected-batch","test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));
        s.ingest("a",source("A")+source("A","-20.00").substr(11),qif::DateOrder::dmy);s.ingest("b",source("B")+source("B","-20.00").substr(11),qif::DateOrder::dmy);
        auto edit=*s.row({"b",1}).draft;auto parts=edit.transaction.allocations();parts[0].amount=Money(-2100,cad);edit.transaction=edit.transaction.corrected(parts[0].amount,parts);s.save({"b",1},0,edit);
        bool refused=false;try{OperationContext c;s.merge_review_batch("different",batch_answers(s),c);}catch(const storage::ImportError&){refused=true;}check(refused && s.current_ledger().size()==4 && s.balance().units()==-6100,"Different effective totals roll back all groups");s.verify();
        s.create_account(2,"Savings",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));s.select_account(1);
        parts[0].amount=Money(-2000,cad);edit.transaction=edit.transaction.corrected(parts[0].amount,parts);s.save({"b",1},1,edit);
        s.decide({"b",1},2,{imports::Disposition::include,{}});
        TransferRequest transfer{};transfer.action=TransferAction::from_draft;transfer.link="linked";transfer.origin=imports::Occurrence{"b",1};transfer.batch_revision=3;transfer.allocation="source-0";transfer.destination=2;transfer.expected_sequence=s.transfer_sequence();s.apply_transfer("generate",transfer);s.ingest("c",source("C","-20.00"),qif::DateOrder::dmy);
        refused=false;try{OperationContext c;s.merge_review_batch("linked-loser",batch_answers(s),c);}catch(const storage::ImportError&){refused=true;}check(refused && !s.review_outcome("linked-loser") && s.balance().units()==-8000,"Linked loser refuses whole batch");s.verify();
    }
    {
        const auto path=dir/"clean-remainder";
        {auto s=ImportStore::create(path,"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));
        s.ingest("a",source("Original")+source("Original").substr(11),qif::DateOrder::dmy);s.ingest("b",source("New")+source("New").substr(11),qif::DateOrder::dmy);
        auto answers=batch_answers(s);answers.at(0).selected={{"b",0},{"b",1}};answers.at(0).survivor=imports::Occurrence{"b",0};OperationContext c;s.merge_review_batch("partial-new",answers,c);
        auto sheet=s.review_sheet();check(sheet.questions.size()==1 && sheet.questions.front().kind==ReviewKind::same && sheet.questions.front().rows.size()==2,"Clean original remainder remains unanswered");s.verify();s.backup_to(dir/"remainder-backup","test");}
        {auto s=ImportStore::open(path,"test");check(s.review_sheet().questions.size()==1,"Remainder survives reopening");answer(s,"separate-remainder",ReviewAction::separate);check(s.review_sheet().questions.empty(),"Later answer retires pending remainder");s.undo_review("undo-separate-remainder");check(s.review_sheet().questions.size()==1,"Undo restores unanswered remainder");s.undo_review("undo-partial-new");check(s.review_sheet().questions.at(0).rows.size()==4 && s.balance().units()==-4000,"Undo restores original group");s.verify();}
        {auto s=ImportStore::open(dir/"remainder-backup","test");check(s.review_sheet().questions.size()==1,"Backup retains unanswered remainder");s.verify();}
    }
    std::cout<<"Batch Review tests passed\n";
}
void fault_tests(const std::filesystem::path& dir,int first_mode=0,int end=8) {
    const Currency cad("CAD");fault_vfs::install();
    for(int mode=first_mode;mode<end;++mode){
        const auto base=dir/("base-"+std::to_string(mode));
        ReviewAnswer request;std::vector<ReviewAnswer> batch_request;
        {
            auto store=ImportStore::create(base,"test","Checking",cad,"2026-01-01");store.opening(0,"2026-01-01",Money(0,cad));
            if(mode<2 || mode>=4){store.ingest("a",source("SYNTHETIC-REVIEW-MARKER"),qif::DateOrder::dmy);store.accept_all("accept");store.ingest("b",source("Other"),qif::DateOrder::dmy);}
            else{store.create_account(2,"Wise",cad,"2026-01-01");store.select_account(2);store.opening(0,"2026-01-01",Money(0,cad));store.ingest("in",source("SYNTHETIC-REVIEW-MARKER","10.00"),qif::DateOrder::dmy);store.select_account(1);store.ingest("out",std::string("!Type:Bank\nD01/01/2026\nT-10.40\nPTransfer\nL[Wise]\n^\n"),qif::DateOrder::dmy);}
            if(mode>=4){store.accept_all("accept-b",true);store.ingest("c",source("Third"),qif::DateOrder::dmy);}
            if(mode>=6){store.ingest("extra-a",source("SYNTHETIC-REVIEW-MARKER","-20.00"),qif::DateOrder::dmy);store.ingest("extra-b",source("Other","-20.00"),qif::DateOrder::dmy);batch_request=batch_answers(store);}
            const auto sheet=store.review_sheet();request.generation=sheet.generation;request.question=sheet.questions.at(0).key;request.action=(mode<2 || mode>=4)?ReviewAction::merge:ReviewAction::link;request.selected=(mode<2 || mode>=4)?std::vector<imports::Occurrence>{{"a",0},{"b",0}}:std::vector<imports::Occurrence>{{"out",0},{"in",0}};request.split_difference=true;if(mode>=4){request.selected.push_back({"c",0});request.survivor=imports::Occurrence{"a",0};}
            if(mode%2){if(mode>=6){OperationContext context;store.merge_review_batch("answer",batch_request,context);}else store.answer_review("answer",request);}
        }
        const auto apply=[&](ImportStore& s){if(mode%2)s.undo_review("operation");else if(mode>=6){OperationContext context;s.merge_review_batch("operation",batch_request,context);}else s.answer_review("operation",request);};
        const auto trial=dir/"trial";
        std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);
        int positions=0;
        {
            auto s=ImportStore::open(trial,"test");
            fault_vfs::arm(-1);
            apply(s);
            positions=fault_vfs::seen;
            fault_vfs::disarm();
            check(s.review_outcome("operation").has_value(),"Unfaulted operation completed");
        }
        check(positions>0 && positions<2000,"Expected bounded fault trace");
        for (const int nth : fault_vfs::sweep_positions(positions)){
            if(nth==1 || nth%25==0)std::cout<<"Review scenario "<<mode<<", point "<<nth<<"/"<<positions<<std::endl;
            std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);bool fired;
            {auto s=ImportStore::open(trial,"test");fault_vfs::arm(nth,nth%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{apply(s);}catch(const std::exception&){}fired=fault_vfs::fired;fault_vfs::disarm();}
            {auto s=ImportStore::open(trial,"test");s.verify();if(mode>=6){const bool complete=s.review_outcome("operation").has_value();const bool merged=mode==6?complete:!complete;check(s.current_ledger().size()==(merged?2:5) && s.balance().units()==(merged?-3000:-7000),"Fault leaves all or none of batch");}if(!s.review_outcome("operation"))apply(s);check(s.review_outcome("operation").has_value(),"Retry completed");if(mode>=6)check(s.current_ledger().size()==(mode==6?2:5) && s.balance().units()==(mode==6?-3000:-7000),"Retry exact batch result");s.verify();}
            {auto s=ImportStore::open(trial,"test");s.verify();if(mode>=6)check(s.current_ledger().size()==(mode==6?2:5) && s.balance().units()==(mode==6?-3000:-7000),"Restored exact batch result");}
            std::ifstream bytes(trial,std::ios::binary);const std::string raw{std::istreambuf_iterator<char>(bytes),{}};check(raw.find("SYNTHETIC-REVIEW-MARKER")==std::string::npos,"Encrypted Review storage");
            check(fired,"Planned write/sync fault reached");
        }
        check(positions>0,"Fault sweep reached writes");std::cout<<"Review fault mode "<<mode<<": "<<positions<<" positions\n";
        for(const auto phase:{ispentit::storage::ImportPhase::before_commit,ispentit::storage::ImportPhase::after_commit}){
            const auto trial=dir/"crash";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);
            const auto child=fork();check(child>=0,"fork");if(child==0){try{auto s=ImportStore::open(trial,"test");s.observer([&](auto p){if(p==phase)_exit(71);});apply(s);_exit(72);}catch(...){_exit(73);}}
            int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71,"Crash boundary reached");
            auto s=ImportStore::open(trial,"test");check(s.review_outcome("operation").has_value()==(phase==ispentit::storage::ImportPhase::after_commit),"Durable boundary");if(mode>=6){const bool merged=mode==6?(phase==ispentit::storage::ImportPhase::after_commit):(phase==ispentit::storage::ImportPhase::before_commit);check(s.balance().units()==(merged?-3000:-7000),"Interrupted batch exact balance");}if(!s.review_outcome("operation"))apply(s);s.verify();
        }
    }
}
void policy_tests(const std::filesystem::path& dir) {
    const Currency cad("CAD"),usd("USD");
    check(imports::posting_distance("2026-12-31","2027-01-07")==7,"Calendar window crosses years");
    check(imports::posting_distance("2024-02-28","2024-03-01")==2,"Leap day counted");
    check(imports::link_amount_candidate(Money(-10000,cad),Money(9600,cad),true),"Inclusive four percent");
    check(!imports::link_amount_candidate(Money(-10000,cad),Money(9599,cad),true),"Beyond four percent");
    check(!imports::link_amount_candidate(Money(-9600,cad),Money(10000,cad),true),"Incoming cannot exceed outgoing");
    check(!imports::link_amount_candidate(Money(-10000,cad),Money(9600,cad),false),"Difference needs destination evidence");
    check(!imports::link_amount_candidate(Money(-10000,cad),Money(10000,usd),true),"Currency boundary");
    check(imports::link_amount_candidate(Money(INT64_MIN,cad),Money(INT64_MAX,cad),true),"Signed limit without overflow");
    const auto path=dir/"policy";
    {
        auto s=ImportStore::create(path,"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));s.create_account(2,"Visa",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));
        s.ingest("receipt",source("CRA","10.00"),qif::DateOrder::dmy);s.select_account(1);s.ingest("payment",source("Tax","-10.00"),qif::DateOrder::dmy);
        check(s.review_sheet().questions.size()==1,"Equal nearby amounts suggested");
        LinkExclusion rule{"exclude-cra","payee","cra",0,false,false};
        auto preview=s.preview_link_exclusion(rule);check(preview.comparisons.size()==1,"Preview either endpoint");
        s.save_link_exclusion("save-exclusion",rule,preview.generation);s.save_link_exclusion("save-exclusion",rule,preview.generation);
        check(s.review_sheet().questions.empty(),"Dataset exclusion suppresses incoming endpoint");s.verify();
        rule.account=1;preview=s.preview_link_exclusion(rule);check(preview.comparisons.size()==1,"Account scope restores other-account endpoint");s.save_link_exclusion("edit-exclusion",rule,preview.generation);
        check(s.review_sheet().questions.size()==1,"Account scope is endpoint scope");
        answer(s,"reject",ReviewAction::not_linked);rule.removed=true;preview=s.preview_link_exclusion(rule);s.save_link_exclusion("remove-exclusion",rule,preview.generation);check(s.review_sheet().questions.empty(),"Saved No survives rule removal");s.verify();
        rule.expression="(";rule.regex=true;bool invalid=false;try{s.preview_link_exclusion(rule);}catch(const std::exception&){invalid=true;}check(invalid,"Malformed regex rejected");
    }
    {auto s=ImportStore::open(path,"test");check(s.review_sheet().questions.empty(),"Decisions survive reopen");s.verify();}
    {
        auto s=ImportStore::create(dir/"exclusion-fields","test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));s.create_account(2,"Visa",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));
        s.ingest("receipt",source("CAFÉ","10.00"),qif::DateOrder::dmy);s.select_account(1);
        s.ingest("payment","!Type:Bank\nD01/01/2026\nT-10.00\nPPayment\nSUncategorized\nECRA reference 123\n$-10.00\n^\n",qif::DateOrder::dmy);
        LinkExclusion rule{"fields","payee","café",0,false,false};
        check(s.preview_link_exclusion(rule).comparisons.size()==1,"Unicode caseless whole-field exclusion");
        rule.expression="café ";check(s.preview_link_exclusion(rule).comparisons.empty(),"Exact preserves whitespace");
        rule.expression="caf";check(s.preview_link_exclusion(rule).comparisons.empty(),"Exact does not match substrings");
        rule.field="memo";rule.regex=true;rule.expression="^CRA reference [0-9]+$";
        auto preview=s.preview_link_exclusion(rule);check(preview.comparisons.size()==1,"Regex checks split memo");s.save_link_exclusion("split-memo",rule,preview.generation);
        check(s.review_sheet().questions.empty(),"Split-memo exclusion suppresses link");
        auto edited=*s.row({"payment",0}).draft;auto parts=edited.transaction.allocations();parts[0].memo="Different reference";edited.transaction=edited.transaction.corrected(Money(-1000,cad),parts);s.save({"payment",0},0,edited);
        check(s.review_sheet().questions.size()==1,"Memo edit refreshes excluded candidate");
        bool stale=false;try{s.save_link_exclusion("stale",rule,preview.generation);}catch(const std::exception&){stale=true;}check(stale,"Stale exclusion preview rejected");s.verify();
    }
    const auto comparisons=[](ImportStore& s){const auto sheet=s.review_sheet();return std::count_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& q){return q.kind==ReviewKind::link && q.rows.size()>1;});};
    struct CategoryCase {std::string outgoing,incoming,payee;bool eligible;bool opening_in=false;};
    const std::vector<CategoryCase> categories{{"Gifts","","Payment",false},{"","Gifts","Payment",false},{"Gifts","Gifts","Payment",false},{"","","Payment",true},{"uncategorized","Uncategorised","Payment",true},{"[Visa]","[Checking]","Payment",true},{"[Third]","","Payment",false},{"","[Third]","Payment",false},{"[Missing]","","Payment",false},{"","","Opening Balance",false},{"","","STARTING BALANCE",false},{"","","Payment",false,true}};
    for(std::size_t n=0;n<categories.size();++n){
        const auto& c=categories[n];auto s=ImportStore::create(dir/("category-"+std::to_string(n)),"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));s.create_account(2,"Visa",cad,"2026-01-01");s.create_account(3,"Third",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));
        if(n==2)s.apply_category_change("gifts",{CategoryAction::create,"gifts","Gifts",{},CategoryKind::leaf},0);
        s.ingest("in",std::string("!Type:Bank\nD02/01/2026\nT10.00\nP")+(c.opening_in?"Opening Balance":"Receipt")+"\nL"+c.incoming+"\n^\n",qif::DateOrder::dmy);s.select_account(1);
        s.ingest("out","!Type:Bank\nD01/01/2026\nT-10.00\nP"+c.payee+"\nL"+c.outgoing+"\n^\n",qif::DateOrder::dmy);
        if((comparisons(s)>0)!=c.eligible)throw std::runtime_error("Category eligibility case "+std::to_string(n)+" yielded "+std::to_string(comparisons(s))+" comparisons");
        if(n==3){
            const imports::Occurrence payment{"out",0};
            auto edit=*s.row(payment).draft;
            edit.payee="Opening Balance";
            edit.payee_owner=FieldOwnership::manual;
            edit.remainder_allocation=edit.transaction.allocations().front().identity;
            s.edit_transaction("opening-payee",payment,0,{},edit);
            check(comparisons(s)==0,"Opening payee invalidates cached eligibility");
            check(s.row(payment).draft->remainder_allocation==edit.remainder_allocation,
                  "Prepared draft exposes the saved balancing split");
            edit.payee="Ordinary payment";
            s.edit_transaction("ordinary-payee",payment,1,{},edit);
            check(comparisons(s)==1,"Ordinary payee restores cached eligibility");
            const LinkExclusion exclusion{"new-memo","memo","New memo",1,false,false};
            s.save_link_exclusion("exclude-new-memo",exclusion,s.review_sheet().generation);
            edit.memo="New memo";
            edit.memo_owner=FieldOwnership::manual;
            s.edit_transaction("hide-payment",payment,2,{},edit);
            check(comparisons(s)==0,"Editor memo refreshes text exclusions");
            s.undo_transaction_edit("undo-hide-payment","hide-payment");
            check(comparisons(s)==1,"Undo restores the eligible payment");
            edit=*s.row(payment).draft;
            edit.date="2026-02-01";
            s.edit_transaction("different-date",payment,4,{},edit);
            check(comparisons(s)==0,"Date edit removes old neighborhood edges");
            edit.date="2026-01-01";
            s.edit_transaction("same-date",payment,5,{},edit);
            check(comparisons(s)==1,"Date restoration restores neighborhood edges");
            check(s.balance()==Money(-1000,cad) && s.acceptance_review().transactions==2,
                  "Text and date edits preserve balance and acceptance membership");
            s.select_account(2);
            const imports::Occurrence receipt{"in",0};
            auto incoming=*s.row(receipt).draft;
            incoming.payee="Starting balance";
            incoming.payee_owner=FieldOwnership::manual;
            s.edit_transaction("opening-receipt",receipt,0,{},incoming);
            check(comparisons(s)==0,"The counterpart's new opening payee removes the suggestion");
            s.undo_transaction_edit("undo-opening-receipt","opening-receipt");
            check(comparisons(s)==1,"Undo restores the counterpart in its original date bucket");
            s.verify();
        }
        if(n==0){
            auto edit=*s.row({"out",0}).draft;auto parts=edit.transaction.allocations();parts[0].category="";edit.transaction=edit.transaction.corrected(edit.transaction.effective_total(),parts);s.save({"out",0},0,edit);check(comparisons(s)==1,"Clearing category restores cached candidate");
            s.select_account(2);edit=*s.row({"in",0}).draft;parts=edit.transaction.allocations();parts[0].category="Gifts";edit.transaction=edit.transaction.corrected(edit.transaction.effective_total(),parts);s.save({"in",0},0,edit);check(comparisons(s)==0,"Categorising counterpart invalidates cached candidate");
            s.select_account(1);TransferRequest request{};request.action=TransferAction::merge;request.link="manual-category-link";request.kept="manual-category-kept";request.expected_sequence=s.transfer_sequence();request.batch_revision=1;request.right_revision=1;
            request.left=transfers::AllocationFact{{1,{"out",0},"source-0"},Money(-1000,cad),"2026-01-01",transfers::State::draft,true};request.right=transfers::AllocationFact{{2,{"in",0},"source-0"},Money(1000,cad),"2026-01-02",transfers::State::draft,true};s.apply_transfer("manual-category-operation",request);s.verify();
        }
    }
    {
        auto s=ImportStore::create(dir/"category-splits","test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));s.create_account(2,"Visa",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));s.ingest("in",source("Receipt","10.00"),qif::DateOrder::dmy);s.select_account(1);
        s.ingest("out","!Type:Bank\nD01/01/2026\nT-20.00\nPPayment\nSGifts\n$-10.00\nSUncategorized\n$-10.00\n^\n",qif::DateOrder::dmy);check(comparisons(s)==1,"Uncategorized split remains eligible beside Gifts");
        const auto sheet=s.review_sheet();const auto q=std::find_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& q){return q.kind==ReviewKind::link && q.rows.size()>1;});ReviewAnswer answer;answer.generation=sheet.generation;answer.question=q->key;answer.action=ReviewAction::link;answer.selected={{"out",0},{"in",0}};answer.left_allocation="source-0";answer.right_allocation="source-0";bool rejected=false;try{s.answer_review("wrong-allocation",answer);}catch(const std::exception&){rejected=true;}check(rejected,"Review cannot link disqualified split through another eligible allocation");answer.left_allocation="source-1";s.answer_review("eligible-allocation",answer);check(s.balance()==Money(-2000,cad),"Eligible split link preserves total");s.verify();
    }
    const auto waiting=dir/"waiting";
    {
        auto s=ImportStore::create(waiting,"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));s.create_account(2,"Visa",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));s.select_account(1);
        s.ingest("payment","!Type:Bank\nD01/01/2026\nT-100.00\nPCard payment\nL[Visa]\n^\n",qif::DateOrder::dmy);
        check(s.transfers().size()==1,"Explicit destination creates one generated counterpart");
        auto sheet=s.review_sheet();check(sheet.questions.size()==1 && !sheet.questions.front().waiting_link.empty(),"One waiting question");
        s.select_account(2);check(s.balance()==Money(10000,cad),"Generated amount counted exactly once");s.select_account(1);
        LinkExclusion rule{"hide-payments","payee","Card payment",0,false,false};auto preview=s.preview_link_exclusion(rule);s.save_link_exclusion("exclude",rule,preview.generation);check(s.review_sheet().questions.size()==1,"Exclusion cannot hide waiting transfer");
        sheet=s.review_sheet();ReviewAnswer accept;accept.generation=sheet.generation;accept.question=sheet.questions.front().key;accept.action=ReviewAction::accept_missing;s.answer_review("accept-missing",accept);check(s.review_sheet().questions.empty(),"Accept without bank match dismisses waiting item");s.verify();s.undo_review("undo-accept");check(s.review_sheet().questions.size()==1,"Undo restores waiting question");s.verify();
    }
    {auto s=ImportStore::open(waiting,"test");check(s.review_sheet().questions.size()==1,"Waiting survives reopening");s.verify();}
    for(const bool committed:{false,true}){
        const auto both=dir/(committed?"both-committed":"both-draft");
        {auto s=ImportStore::create(both,"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));s.create_account(2,"Visa",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));s.select_account(1);
        s.ingest("out","!Type:Bank\nD01/01/2026\nT-100.00\nPPayment\nL[Visa]\n^\n",qif::DateOrder::dmy);if(committed)s.accept_all("accept-out",true);
        s.select_account(2);s.ingest("in","!Type:Bank\nD03/01/2026\nT100.00\nPReceipt\nL[Checking]\n^\n",qif::DateOrder::dmy);if(committed)s.accept_all("accept-in",true);
        check(s.balance()==Money(20000,cad),"Both generated and independent destination visible before repair");
        const auto sheet=s.review_sheet();const auto q=std::find_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& v){return v.kind==ReviewKind::link && v.rows.size()>1;});check(q!=sheet.questions.end(),"Two generated relationships are reviewable");
        check(std::count_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& v){return v.kind==ReviewKind::link && v.rows.size()>1;})==1,"One question names both imported lines");
        check(q->rows.size()==2 && q->rows[0].identity==imports::Occurrence{"out",0} && q->rows[1].identity==imports::Occurrence{"in",0} && q->rows[0].draft.transaction.effective_total().units()<0,"The question starts from the withdrawal");
        ReviewAnswer link;link.question=q->key;link.generation=sheet.generation;link.action=ReviewAction::link;link.selected={{"out",0},{"in",0}};s.answer_review("join",link);
        s.select_account(1);check(s.balance()==Money(-10000,cad),"Checking counts once after joining");s.select_account(2);check(s.balance()==Money(10000,cad),"Visa counts once after joining");s.verify();
        s.undo_review("undo-join");s.select_account(1);check(s.balance()==Money(-20000,cad),"Undo restores Checking generated amount");s.select_account(2);check(s.balance()==Money(20000,cad),"Undo restores Visa generated amount");s.verify();}
        {auto s=ImportStore::open(both,"test");s.verify();}
    }
    {
        auto s=ImportStore::create(dir/"two-payments","test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));s.create_account(2,"Visa",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));s.select_account(1);
        s.ingest("out","!Type:Bank\nD01/01/2026\nT-100.00\nPPayment\nL[Visa]\n^\nD02/01/2026\nT-40.00\nPSecond\nL[Visa]\n^\n",qif::DateOrder::dmy);
        s.select_account(2);s.ingest("in","!Type:Bank\nD01/01/2026\nT100.00\nPReceipt\nL[Checking]\n^\nD02/01/2026\nT40.00\nPSecond receipt\nL[Checking]\n^\n",qif::DateOrder::dmy);
        const auto sheet=s.review_sheet();
        std::vector<ReviewQuestion> pairs;for(const auto& q:sheet.questions)if(q.kind==ReviewKind::link && q.rows.size()>1)pairs.push_back(q);
        check(pairs.size()==2 && pairs[0].rows[0].identity==imports::Occurrence{"out",0} && pairs[0].rows[1].identity==imports::Occurrence{"in",0} && pairs[1].rows[0].identity==imports::Occurrence{"out",1} && pairs[1].rows[1].identity==imports::Occurrence{"in",1},"Two payments stay two questions, each from its withdrawal");
        check(std::none_of(sheet.questions.begin(),sheet.questions.end(),[](const auto& q){return q.kind==ReviewKind::link && q.rows.size()==1 && (q.rows[0].identity.batch=="in");}),"A deposit already on a question is not its own card");
        ReviewAnswer reject;reject.question=pairs[0].key;reject.generation=sheet.generation;reject.action=ReviewAction::not_linked;s.answer_review("reject-one",reject);
        const auto after=s.review_sheet();
        const auto remain=std::find_if(after.questions.begin(),after.questions.end(),[](const auto& q){return q.kind==ReviewKind::link && q.rows.size()>1;});
        check(remain!=after.questions.end() && std::count_if(after.questions.begin(),after.questions.end(),[](const auto& q){return q.kind==ReviewKind::link && q.rows.size()>1;})==1,"Rejecting one payment leaves the other pair");
        check(remain->rows[0].identity==imports::Occurrence{"out",1} && remain->rows[1].identity==imports::Occurrence{"in",1},"The rejected pair does not return from either side");
        s.verify();
    }
    {
        auto s=ImportStore::create(dir/"deposit-created","test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));s.create_account(2,"Visa",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));
        s.ingest("in","!Type:Bank\nD01/01/2026\nT100.00\nPReceipt\nL[Checking]\n^\n",qif::DateOrder::dmy);s.select_account(1);
        s.ingest("out","!Type:Bank\nD01/01/2026\nT-100.00\nPPayment\n^\n",qif::DateOrder::dmy);
        const auto sheet=s.review_sheet();const auto q=std::find_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& v){return v.kind==ReviewKind::link && v.rows.size()>1;});
        check(q!=sheet.questions.end() && std::count_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& v){return v.kind==ReviewKind::link && v.rows.size()>1;})==1,"A one-sided created entry stays one question");
        check(q->rows[0].identity==imports::Occurrence{"in",0} && q->rows[1].identity==imports::Occurrence{"out",0},"The question stays on the deposit when only that line created an entry");
        s.verify();
    }
    std::cout<<"Review matching policy passed\n";
}

void generation_workload(const std::filesystem::path& dir,int count) {
    const Currency cad("CAD");const auto path=dir/"generation";
    std::string bytes="!Type:Bank\n";
    for(int i=0;i<count;++i)bytes+="D01/01/2026\nT-1.00\nPSynthetic "+std::to_string(i)+"\nS[Visa]\n$-2.00\nS[Visa]\n$1.00\n^\n";
    diagnostics::Collector::instance().enable();
    {
        auto s=ImportStore::create(path,"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));
        s.create_account(2,"Visa",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));s.select_account(1);
        s.ingest("accepted",source("Prior balance","25.00"),qif::DateOrder::dmy);s.accept_all("accept-prior",true);
        const auto start=std::chrono::steady_clock::now();s.ingest("payments",bytes,qif::DateOrder::dmy);
        const auto end=std::chrono::steady_clock::now();
        const auto metric=diagnostics::Collector::instance().snapshot().metrics[static_cast<unsigned>(diagnostics::Code::import_generate_transfers)];
        std::cout<<"Generation workload rows="<<count<<" links="<<count*2<<" import_ms="<<std::chrono::duration_cast<std::chrono::milliseconds>(end-start).count()<<" generation_us="<<metric.inclusive<<std::endl;
        check(s.transfers().size()==static_cast<std::size_t>(count*2),"Both signed allocations generate distinct counterparts");
        check(s.committed_balance()==Money(2500,cad),"Generation preserves accepted balance");
        check(s.balance()==Money(2500-count*100,cad),"Source split totals reconcile");
        s.ingest("payments",bytes,qif::DateOrder::dmy);check(s.transfers().size()==static_cast<std::size_t>(count*2),"Retry creates no extra counterparts");
        s.select_account(2);check(s.balance()==Money(count*100,cad),"Signed generated totals reconcile");check(s.committed_balance()==Money(0,cad),"Destination remains unaccepted");s.verify();
    }
    {
        auto s=ImportStore::open(path,"test");s.select_account(1);check(s.transfers().size()==static_cast<std::size_t>(count*2),"All generated history reopens");
        s.accept_all("accept-payments",true);check(s.committed_balance()==Money(2500-count*100,cad),"Source acceptance reconciles");s.select_account(2);check(s.committed_balance()==Money(count*100,cad),"Generated acceptance reconciles");s.verify();
        s.backup_to(dir/"restored","test");
    }
    {auto s=ImportStore::open(dir/"restored","test");s.verify();s.select_account(2);check(s.balance()==Money(count*100,cad),"Restored generated balance reconciles");}
}

void decision_workload(const std::filesystem::path& dir,int count) {
    diagnostics::Collector::instance().enable();
    const Currency cad("CAD");auto s=ImportStore::create(dir/"decisions","test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));
    for(int pass=0;pass<2;++pass){std::string bytes="!Type:Bank\n";for(int i=0;i<count;++i)bytes+="D01/01/2026\nT-"+std::to_string(i+1)+".00\nP"+std::to_string(pass)+" synthetic\n^\n";s.ingest(pass?"b":"a",bytes,qif::DateOrder::dmy);}
    auto sheet=s.review_sheet();check(sheet.questions.size()==static_cast<std::size_t>(count),"Expected duplicate groups");
    auto before=diagnostics::Collector::instance().snapshot();const auto start=std::chrono::steady_clock::now();
    answer(s,"measured",ReviewAction::merge,{{"a",0},{"b",0}},imports::Occurrence{"a",0});
    check(s.review_sheet().questions.size()==static_cast<std::size_t>(count-1),"One question resolved");
    const auto after=diagnostics::Collector::instance().snapshot();
    std::cout<<"Single Review rows="<<count*2<<" elapsed_us="<<std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count()<<"\n";
    for(unsigned i=0;i<static_cast<unsigned>(diagnostics::Code::count);++i){const auto& a=after.metrics[i];const auto& b=before.metrics[i];if(a.calls>b.calls)std::cout<<diagnostics::name(static_cast<diagnostics::Code>(i))<<" calls="<<a.calls-b.calls<<" inclusive_us="<<a.inclusive-b.inclusive<<" exclusive_us="<<a.exclusive-b.exclusive<<"\n";}
    check(s.current_ledger().size()==static_cast<std::size_t>(count*2-1),"One posting removed");s.verify();s.undo_review("undo");check(s.current_ledger().size()==static_cast<std::size_t>(count*2),"Undo restores postings");s.verify();
    for(const bool batch:{false,true}){
        const auto path=dir/(batch?"timed-batch":"timed-single");s.backup_to(path,"test");auto trial=ImportStore::open(path,"test");auto answers=batch_answers(trial);answers.resize(std::min<std::size_t>(34,answers.size()));
        auto expected=trial.balance();const auto questions=trial.review_sheet();for(const auto& a:answers){const auto q=std::find_if(questions.questions.begin(),questions.questions.end(),[&](const auto& q){return q.key==a.question;});expected=expected-q->rows.front().draft.transaction.effective_total();}
        const auto start=std::chrono::steady_clock::now();
        if(batch){OperationContext c;trial.merge_review_batch("timed",answers,c);trial.review_sheet();}
        else for(std::size_t i=0;i<answers.size();++i){answers[i].generation=trial.review_sheet().generation;trial.answer_review("timed-"+std::to_string(i),answers[i]);trial.review_sheet();}
        const auto elapsed=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count();
        check(trial.balance()==expected,"Timed decisions reconcile exact balance");check(trial.current_ledger().size()==static_cast<std::size_t>(count*2)-answers.size(),"Timed decisions remove only selected postings");trial.verify();
        std::cout<<(batch?"Batch":"One-by-one")<<" groups="<<answers.size()<<" elapsed_us="<<elapsed<<std::endl;
    }

}
void review_benchmark(const std::filesystem::path& dir) {
    const Currency cad("CAD");const auto path=dir/"benchmark";
    const auto start=std::chrono::steady_clock::now();
    auto s=ImportStore::create(path,"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));s.create_account(2,"Savings",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));
    constexpr int count=10000;
    for(int account=1;account<=2;++account){
        s.select_account(account);std::string bytes="!Type:Bank\n";
        for(int i=0;i<count;++i){const std::chrono::year_month_day date(std::chrono::sys_days(std::chrono::year(1990)/1/1)+std::chrono::days(i));
            const auto pad=[](unsigned n){return (n<10?"0":"")+std::to_string(n);};
            bytes+="D"+std::to_string(int(date.year()))+"-"+pad(unsigned(date.month()))+"-"+pad(unsigned(date.day()))+"\nT"+(account==1?"-":"")+std::to_string(i+1)+".00\nPTransfer "+std::to_string(i)+"\n^\n";
        }
        s.ingest(account==1?"out":"in",bytes,qif::DateOrder::dmy);
    }
    const auto imported=std::chrono::steady_clock::now();auto sheet=s.review_sheet();const auto built=std::chrono::steady_clock::now();check(sheet.questions.size()==count,"Every unique exact pair is suggested once");
    for(int i=0;i<5;++i)check(s.review_sheet().questions.size()==count,"Read-only opens preserve count");const auto opened=std::chrono::steady_clock::now();
    s.select_account(1);auto edit=*s.row({"out",5000}).draft;auto aa=edit.transaction.allocations();aa[0].amount=Money(-123456789,cad);edit.transaction=edit.transaction.corrected(aa[0].amount,aa);s.save({"out",5000},0,edit);
    check(s.review_sheet().questions.size()==count-1,"Amount edit removes only its pair");const auto changed=std::chrono::steady_clock::now();
    edit.date="1980-01-01";aa=edit.transaction.allocations();aa[0].amount=Money(-500100,cad);edit.transaction=edit.transaction.corrected(aa[0].amount,aa);s.save({"out",5000},1,edit);check(s.review_sheet().questions.size()==count-1,"Equal amount years apart is not suggested");
    edit.date=s.row({"out",5000}).source.date;s.save({"out",5000},2,edit);check(s.review_sheet().questions.size()==count,"Date edit restores new neighborhood");
    const auto ms=[](auto a,auto b){return std::chrono::duration_cast<std::chrono::milliseconds>(b-a).count();};
    std::cout<<"Review workload: "<<count*2<<" rows, "<<count<<" expected pairs, zero unexpected pairs; import "<<ms(start,imported)<<" ms, first Review "<<ms(imported,built)<<" ms, five cached opens "<<ms(built,opened)<<" ms, save and affected Review "<<ms(opened,changed)<<" ms\n";
}

void policy_faults(const std::filesystem::path& dir,int first_mode=0,int end=6) {
    const Currency cad("CAD");fault_vfs::install();
    const std::string payment="!Type:Bank\nD01/01/2026\nT-100.00\nPSYNTHETIC-LINK-LEARNING-MARKER\nL[Visa]\n^\n";
    for(int mode=first_mode;mode<end;++mode){
        const auto base=dir/("policy-base-"+std::to_string(mode));ReviewAnswer request;std::int64_t generation=0;
        const LinkExclusion exclusion{"exclude-marker","payee","SYNTHETIC-LINK-LEARNING-MARKER",0,false,false};
        {
            auto s=ImportStore::create(base,"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));s.create_account(2,"Visa",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));s.select_account(1);
            if(mode==0){s.ingest("out",source("SYNTHETIC-LINK-LEARNING-MARKER"),qif::DateOrder::dmy);s.select_account(2);s.ingest("in",source("Receipt","10.00"),qif::DateOrder::dmy);generation=s.preview_link_exclusion(exclusion).generation;}
            if(mode>=2){s.ingest("out",payment,qif::DateOrder::dmy);
                if(mode>=4){s.accept_all("commit-out",true);s.select_account(2);s.ingest("in","!Type:Bank\nD03/01/2026\nT100.00\nPReceipt\nL[Checking]\n^\n",qif::DateOrder::dmy);s.accept_all("commit-in",true);}
                const auto sheet=s.review_sheet();const auto q=std::find_if(sheet.questions.begin(),sheet.questions.end(),[&](const auto& item){return mode<4?!item.waiting_link.empty():item.kind==ReviewKind::link && item.rows.size()>1;});check(q!=sheet.questions.end(),"Recovery baseline question");
                request.generation=sheet.generation;request.question=q->key;request.action=mode<4?ReviewAction::accept_missing:ReviewAction::link;if(mode>=4)request.selected={{"out",0},{"in",0}};
                if(mode==3 || mode==5)s.answer_review("baseline-answer",request);
            }
            s.verify();
        }
        const auto apply=[&](ImportStore& s){
            if(mode==0)s.save_link_exclusion("operation",exclusion,generation);
            else if(mode==1){s.select_account(1);s.ingest("operation",payment+"D02/01/2026\nT-1.00\nPSYNTHETIC-LINK-LEARNING-MARKER\nS[Visa]\n$-2.00\nS[Visa]\n$1.00\n^\n",qif::DateOrder::dmy);check(s.transfers().size()==3,"Recovery preserves all generated allocations");}
            else if(mode==3 || mode==5)s.undo_review("operation");
            else s.answer_review("operation",request);
        };
        const auto outcome=[&](ImportStore& s){if(mode!=1)return s.review_outcome("operation").has_value();s.select_account(1);const auto batches=s.batches();return std::any_of(batches.begin(),batches.end(),[](const auto& b){return b.id=="operation";});};
        const auto trial=dir/"policy-trial";
        std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);
        int positions=0;
        {
            auto s=ImportStore::open(trial,"test");
            fault_vfs::arm(-1);
            apply(s);
            positions=fault_vfs::seen;
            fault_vfs::disarm();
            check(outcome(s),"Unfaulted operation completed");
        }
        check(positions>0 && positions<2500,"Expected bounded fault trace");
        for (const int nth : fault_vfs::sweep_positions(positions)){
            if(nth==1 || nth%25==0)std::cout<<"Review scenario "<<mode<<", point "<<nth<<"/"<<positions<<std::endl;
            std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);bool fired;
            {auto s=ImportStore::open(trial,"test");fault_vfs::arm(nth,nth%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{apply(s);}catch(const std::exception&){}fired=fault_vfs::fired;fault_vfs::disarm();}
            {auto s=ImportStore::open(trial,"test");s.verify();apply(s);check(outcome(s),"Recovery retry completed");s.verify();}
            {auto s=ImportStore::open(trial,"test");s.verify();}
            std::ifstream file(trial,std::ios::binary);const std::string bytes{std::istreambuf_iterator<char>(file),{}};check(bytes.find("SYNTHETIC-LINK-LEARNING-MARKER")==std::string::npos,"Encrypted exclusion and transfer storage");
            check(fired,"Planned write/sync fault reached");
        }
        check(positions>0,"Recovery sweep reached writes");std::cout<<"Review policy fault mode "<<mode<<": "<<positions<<" positions\n"<<std::flush;
        for(const auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}){
            const auto trial=dir/"policy-crash";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);
            const auto child=fork();check(child>=0,"fork");if(child==0){try{auto s=ImportStore::open(trial,"test");s.observer([&](auto point){if(point==phase)_exit(75);});apply(s);_exit(2);}catch(...){_exit(3);}}
            int status=0;waitpid(child,&status,0);check(WIFEXITED(status)&&WEXITSTATUS(status)==75,"Interrupted at durable boundary");
            auto s=ImportStore::open(trial,"test");s.verify();check(outcome(s)==(phase==storage::ImportPhase::after_commit),"Receipt agrees with durable boundary");apply(s);s.verify();
        }
    }
}

std::int64_t edit_revision(ImportStore& s,const imports::Occurrence& id){for(const auto& b:s.batches())if(b.id==id.batch)return b.revision;throw std::runtime_error("No batch");}
std::optional<EntryToken> edit_token(ImportStore& s,const imports::Occurrence& id){return s.transaction_accepted(id)?std::optional(s.committed_entry(id).token):std::nullopt;}
imports::DraftRow edit_row(ImportStore& s,const imports::Occurrence& id){return s.transaction_accepted(id)?s.committed_entry(id).current.draft:*s.row(id).draft;}
LedgerSelectionEdit selection_request(ImportStore& s,LedgerSelectionAction action,std::vector<imports::Occurrence> ids,std::string payee={}){
    return {action,s.account().identity,s.ledger_edit_generation(),std::move(ids),std::move(payee),false,{},false};
}
LedgerSelectionEdit memo_request(ImportStore& s,std::vector<imports::Occurrence> ids,std::string memo,bool overwrite){
    auto request=selection_request(s,LedgerSelectionAction::set_memo,std::move(ids));request.memo=std::move(memo);request.overwrite_memo=overwrite;return request;
}
void selection_edit_tests(const std::filesystem::path& dir){
    const Currency cad("CAD");const std::vector<imports::Occurrence> ids{{"old",0},{"old",1},{"new",0},{"new",1}};
    auto s=ImportStore::create(dir/"selection","test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));
    const auto rows=source("APPLE.COM","-10","Source memo")+"D02/01/2026\nT-20\nPOther\n^\n";
    s.ingest("old",rows,qif::DateOrder::dmy);s.accept_all("accept",false);s.ingest("new",source("New","-30")+"D03/01/2026\nT-40\nPLast\n^\n",qif::DateOrder::dmy);
    std::vector<imports::DraftRow> originals;for(const auto& id:ids)originals.push_back(edit_row(s,id));
    OperationContext context;auto rename=selection_request(s,LedgerSelectionAction::rename_payee,ids,"APPLE");
    s.edit_transactions("rename",rename,context);s.edit_transactions("rename",rename,context);
    for(const auto& id:ids)check(edit_row(s,id).payee=="APPLE" && edit_row(s,id).payee_owner==FieldOwnership::manual,"Rename assigns manual payees");
    auto changed=rename;changed.payee="Changed retry";bool refused=false;try{s.edit_transactions("rename",changed,context);}catch(...){refused=true;}check(refused,"Changed retry rejected");
    s.undo_transaction_edit("undo-rename","rename");for(std::size_t i=0;i<ids.size();++i)check(edit_row(s,ids[i]).payee==originals[i].payee && edit_row(s,ids[i]).payee_owner==originals[i].payee_owner,"Group Undo restores ownership");
    // Correct date, money and splits first; Restore must reverse all of them together.
    for(std::size_t i=0;i<ids.size();++i){auto edit=edit_row(s,ids[i]);edit.date="2026-02-01";edit.payee="Edited";edit.payee_owner=FieldOwnership::manual;edit.memo="Edited memo";edit.memo_owner=FieldOwnership::manual;
        auto parts=edit.transaction.allocations();parts[0].amount=parts[0].amount+Money(100,cad);Allocation extra{"","Extra",Money(0,cad)};parts.push_back(extra);
        edit.transaction=edit.transaction.corrected(edit.transaction.effective_total()+Money(100,cad),parts);s.edit_transaction("edit-"+std::to_string(i),ids[i],edit_revision(s,ids[i]),edit_token(s,ids[i]),edit);}
    auto restore=selection_request(s,LedgerSelectionAction::restore_imported,ids);OperationContext restoreContext;
    s.edit_transactions("restore",restore,restoreContext);s.edit_transactions("restore",restore,restoreContext);
    for(std::size_t i=0;i<ids.size();++i){auto row=edit_row(s,ids[i]);check(row.payee==originals[i].payee && row.memo==originals[i].memo && row.date==originals[i].date && row.transaction.effective_total()==originals[i].transaction.effective_total() && row.transaction.allocations().size()==1 && row.payee_owner==FieldOwnership::source,"Restore original complete transaction");}
    check(s.committed_balance().units()==-3000 && s.projected_balance()->units()==-10000,"Restore balances reconcile");
    s.verify();s.undo_transaction_edit("undo-restore","restore");
    for(const auto& id:ids){const auto row=edit_row(s,id);check(row.payee=="Edited" && row.transaction.allocations().size()==2 && row.payee_owner==FieldOwnership::manual,"Restore Undo restores edited splits and fields");}
    auto stale=selection_request(s,LedgerSelectionAction::rename_payee,ids,"Stale");s.ingest("another",source("Another","5"),qif::DateOrder::dmy);
    refused=false;try{s.edit_transactions("stale",stale,context);}catch(...){refused=true;}check(refused && !s.review_outcome("stale"),"Stale snapshot rejected");
    auto invalid=selection_request(s,LedgerSelectionAction::restore_imported,{ids[0],{"~transfer-no-source",0}});
    refused=false;try{s.edit_transactions("invalid",invalid,context);}catch(...){refused=true;}check(refused && edit_row(s,ids[0]).payee=="Edited" && !s.review_outcome("invalid"),"Invalid member rejects entire selection");
    s.ingest("broken",source("Broken","bad"),qif::DateOrder::dmy);
    const imports::Occurrence broken{"broken",0};const auto brokenSource=s.row(broken).source;
    imports::DraftRow repaired{brokenSource.date,brokenSource.payee,brokenSource.memo,Transaction::repaired_import({},Money(-100,cad),{{"","",Money(-100,cad)}})};
    s.save(broken,edit_revision(s,broken),repaired);
    auto missing=selection_request(s,LedgerSelectionAction::restore_imported,{ids[0],broken});
    refused=false;try{s.edit_transactions("missing",missing,context);}catch(...){refused=true;}check(refused && !s.review_outcome("missing") && edit_row(s,ids[0]).payee=="Edited","Missing original amount rejects entire restoration");
    // Cancellation after the first child write still rolls back the entire command.
    auto cancelled=selection_request(s,LedgerSelectionAction::rename_payee,ids,"Cancelled");OperationContext cancel;int writes=0;cancel.progress=[&](auto phase){if(phase=="Updating selected transactions" && ++writes==2)cancel.request();};
    refused=false;try{s.edit_transactions("cancel",cancelled,cancel);}catch(const OperationCancelled&){refused=true;}check(refused && !s.review_outcome("cancel"),"Cancellation rolls back group");
    for(const auto& id:ids)check(edit_row(s,id).payee=="Edited","Cancellation preserves all rows");
    OperationContext finalContext;restore=selection_request(s,LedgerSelectionAction::restore_imported,ids);s.edit_transactions("final",restore,finalContext);s.verify();
    // Full reopening, rather than only inspecting the current connection.
    {auto copy=dir/"selection-backup";s.backup_to(copy,"test");auto reopened=ImportStore::open(copy,"test");reopened.verify();check(edit_row(reopened,ids[0]).payee=="APPLE.COM","Restored values survive reopen");reopened.undo_transaction_edit("reopen-undo","final");reopened.verify();check(edit_row(reopened,ids[0]).payee=="Edited","Durable group can be reversed exactly");}
    auto linked=ImportStore::create(dir/"selection-links","test","Checking",cad,"2026-01-01");assignment_setup(linked);OperationContext assign;linked.assign_transfer_batch("assign",assignment_requests(linked),assign);
    OperationContext removal;refused=false;std::string message;try{linked.edit_transactions("delete-linked",selection_request(linked,LedgerSelectionAction::remove,{{"out",1},{"out",0}}),removal);}catch(const std::exception& error){refused=true;message=error.what();}
    check(refused && message=="These transactions are linked to other accounts. They stay in this account." && !linked.review_outcome("delete-linked") && linked.current_ledger().size()==3,"Linked rows stay when Delete has no ordinary transaction");assignment_check(linked,true);
    linked.accept_all("accept",true);
    const std::vector<imports::Occurrence> linkedIds{{"out",0},{"out",1}};OperationContext linkContext;
    linked.edit_transactions("rename",selection_request(linked,LedgerSelectionAction::rename_payee,linkedIds,"Renamed transfer"),linkContext);assignment_check(linked,true);linked.verify();
    OperationContext linkRestore;linked.edit_transactions("restore",selection_request(linked,LedgerSelectionAction::restore_imported,linkedIds),linkRestore);linked.verify();linked.undo_transaction_edit("undo-restore","restore");assignment_check(linked,true);linked.verify();
}
void deletion_faults(const std::filesystem::path& dir){
    fault_vfs::install();const Currency cad("CAD");
    for(int mode=0;mode<4;++mode){
        const bool undo=mode%2==1, linked=mode>=2;
        const auto base=dir/("deletion-base-"+std::to_string(mode));LedgerSelectionEdit request;
        {auto s=ImportStore::create(base,"test","Checking",cad,"2026-01-01");
            if(linked){
                s.create_account(2,"Savings",cad,"2026-01-01");
                TransferRequest transfer{};transfer.action=TransferAction::manual;transfer.link="pair";transfer.destination=2;
                transfer.expected_sequence=s.transfer_sequence();transfer.amount=Money(-1000,cad);transfer.date="2026-01-01";
                s.apply_transfer("pair",transfer);
                s.accept_all("accept",true);
                request=selection_request(s,LedgerSelectionAction::remove,{s.current_ledger().front().identity});
                request.delete_counterparts=true;
            }else{
                assignment_setup(s);OperationContext assign;s.assign_transfer_batch("assign",assignment_requests(s),assign);
                s.select_account(1);s.ingest("plain",source("Coffee","-1.00"),qif::DateOrder::dmy);s.accept_all("accept",true);
                request=selection_request(s,LedgerSelectionAction::remove,{{"out",0},{"out",1},{"plain",0}});
            }
            if(undo){OperationContext c;s.edit_transactions("delete",request,c);}}
        const auto apply=[&](ImportStore& s){s.select_account(1);if(undo)s.undo_transaction_edit("operation","delete");else{OperationContext c;s.edit_transactions("operation",request,c);}};
        const auto verify=[&](ImportStore& s,bool saved){
            s.verify();const bool plain_gone=undo?!saved:saved;s.select_account(1);
            if(linked){
                check(s.balance().units()==(plain_gone?0:-1000) && s.current_ledger().size()==(plain_gone?0u:1u),"Linked deletion or Undo reconciles the origin");
                s.select_account(2);
                check(s.balance().units()==(plain_gone?0:1000) && s.current_ledger().size()==(plain_gone?0u:1u),"Linked deletion or Undo reconciles the destination");
                s.select_account(1);
                return;
            }
            check(s.balance().units()==(plain_gone?-425639:-425739),"Ordinary deletion is atomic and linked rows stay");
            bool plain=false;for(const auto& row:s.current_ledger())if(row.identity.batch=="plain")plain=true;
            check(plain!=plain_gone && s.transfers().size()==3 && !s.transfers().front().link.unresolved,"Coffee follows the deletion and the links stay");
            s.select_account(2);check(s.balance().units()==425639,"Other account is unchanged");s.select_account(1);
        };
        const int positions = fault_vfs::sweep(600, [&](int nth) {const auto trial=dir/"deletion-trial";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);bool fired=false;
            {auto s=ImportStore::open(trial,"test");fault_vfs::arm(nth,nth%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{apply(s);}catch(...){if(!fault_vfs::fired)throw;}fired=fault_vfs::fired;fault_vfs::disarm();}
            {auto s=ImportStore::open(trial,"test");verify(s,s.review_outcome("operation").has_value());apply(s);apply(s);verify(s,true);}
            return fired;
        });
        check(positions>0,"Deletion fault sweep completed");std::cout<<"Deletion fault mode "<<mode<<": "<<positions<<" positions"<<std::endl;
        for(auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}){const auto trial=dir/"deletion-crash";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);const auto child=fork();check(child>=0,"fork");if(child==0){try{auto s=ImportStore::open(trial,"test");s.observer([&](auto p){if(p==phase)_exit(71);});apply(s);_exit(72);}catch(...){_exit(73);}}int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71,"Deletion crash boundary reached");auto s=ImportStore::open(trial,"test");verify(s,phase==storage::ImportPhase::after_commit);apply(s);verify(s,true);}
    }
}

void deletion_benchmark(const std::filesystem::path& dir,int count){
    const Currency cad("CAD");auto s=ImportStore::create(dir/"delete-benchmark","test","Checking",cad,"2026-01-01");
    std::string records="!Type:Bank\n";std::vector<imports::Occurrence> ids;
    for(int i=0;i<count;++i){records+="D01/01/2026\nT-"+std::to_string(i+1)+"\nPTransaction "+std::to_string(i)+"\n^\n";ids.push_back({"rows",static_cast<std::size_t>(i)});}
    s.ingest("rows",records,qif::DateOrder::dmy);s.accept_all("accept",false);const auto balance=s.balance();
    const auto timed=[&](const char* label,auto action){const auto start=std::chrono::steady_clock::now();action();std::cout<<count<<" rows "<<label<<" "<<std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count()<<" s"<<std::endl;};
    OperationContext apply;timed("delete",[&]{s.edit_transactions("delete",selection_request(s,LedgerSelectionAction::remove,ids),apply);});check(s.balance().units()==0 && s.current_ledger().empty(),"All benchmark rows deleted");
    timed("Undo",[&]{s.undo_transaction_edit("undo","delete");});check(s.balance()==balance && s.current_ledger().size()==ids.size(),"Benchmark Undo restores all rows and balance");
    timed("full audit",[&]{s.verify();});
}
// Opt-in large-text fixture crosses both audit byte budgets with fewer rows.
void audit_eviction_tests(const std::filesystem::path& dir){
    const auto path=dir/"audit-eviction";const Currency cad("CAD");
    constexpr int count=10000;const std::string memo(6000,'x');
    {auto s=ImportStore::create(path,"test","Audit",cad,"2026-01-01");
    std::string records="!Type:Bank\n";std::vector<imports::Occurrence> ids;
    for(int i=0;i<count;++i){records+="D01/01/2026\nT-"+std::to_string(i+1)+"\nPTransaction "+std::to_string(i)+"\nM"+memo+"\n^\n";ids.push_back({"rows",static_cast<std::size_t>(i)});}
    s.ingest("rows",records,qif::DateOrder::dmy);records.clear();records.shrink_to_fit();s.accept_all("accept",false);const auto balance=s.balance();
    OperationContext apply;s.edit_transactions("delete",selection_request(s,LedgerSelectionAction::remove,ids),apply);
    s.undo_transaction_edit("undo","delete");check(s.balance()==balance,"Eviction Undo preserves balance");
    OperationContext cancelled;bool reached=false,stopped=false;
    cancelled.progress=[&](auto phase){if(phase=="Verifying committed change history"){reached=true;cancelled.request();}};
    try{s.verify(&cancelled);}catch(const OperationCancelled&){stopped=true;}
    check(reached && stopped,"Cancellation after category cache eviction");s.verify();
    for(const auto& row:s.current_ledger())check(row.draft.memo==memo,"Eviction preserves long source text");}
    {auto s=ImportStore::open(path,"test");check(s.current_ledger().size()==count,"Reopened eviction audit");}
    sqlite3* raw=nullptr;check(sqlite3_open(path.c_str(),&raw)==SQLITE_OK,"Open synthetic corruption fixture");check(sqlite3_key(raw,"test",4)==SQLITE_OK,"Synthetic key");
    check(sqlite3_exec(raw,"DROP TRIGGER entry_allocation_meta_immutable;UPDATE entry_allocation_meta SET position=9 WHERE batch='rows' AND ordinal=9999 AND revision=1 AND position=0",nullptr,nullptr,nullptr)==SQLITE_OK,"Displace final-row historical metadata");check(sqlite3_close(raw)==SQLITE_OK,"Close synthetic corruption fixture");
    bool rejected=false;try{ImportStore::open(path,"test");}catch(const std::exception&){rejected=true;}check(rejected,"Corruption beyond cache boundaries rejected");
    std::cout<<"Audit byte-budget eviction, cancellation, retry, reopened Undo and late historical corruption passed\n";
}
void linked_deletion_tests(const std::filesystem::path& dir){
    const Currency cad("CAD");
    for(const bool accepted:{false,true})for(const int account:{1,2})for(const bool remove_other:{false,true}){
        const auto path=dir/("single-"+std::to_string(accepted)+"-"+std::to_string(account)+"-"+std::to_string(remove_other));
        auto s=ImportStore::create(path,"test","Checking",cad,"2026-01-01");
        s.create_account(2,"Savings",cad,"2026-01-01");
        const std::string evidence="!Type:Bank\nD01/01/2026\nT-10.00\nPPayment\nL[Savings]\n^\n";
        s.ingest("source",evidence,qif::DateOrder::dmy);
        if(accepted)s.accept_all("accept",true);
        s.select_account(account);
        const auto id=s.current_ledger().front().identity;
        auto request=selection_request(s,LedgerSelectionAction::remove,{id});
        request.keep_counterpart=!remove_other;
        request.delete_counterparts=remove_other;
        OperationContext context;
        const auto preview=s.preview_deletion(request,context);
        check(preview.links==1 && preview.counterpart && preview.counterpart->imported==(account==2),"Single delete identifies the other posting");
        check(preview.counterpart->category==(account==2?"[Savings]":""),"Keep preview preserves only an imported destination");
        const auto prior=s.action_token();
        OperationContext cancelled;
        cancelled.progress=[&](auto text){if(text=="Finishing deletion")cancelled.request();};
        bool stopped=false;
        try{s.edit_transactions("delete",request,cancelled);}catch(const OperationCancelled&){stopped=true;}
        check(stopped && s.action_token()==prior && !s.review_outcome("delete"),"Cancellation after both accounts were staged rolls back the deletion");
        s.verify();
        s.edit_transactions("delete",request,context);
        s.edit_transactions("delete",request,context);
        const auto check_removed=[&] {
            check(s.account().identity==account && s.current_ledger().empty() && s.balance().units()==0,"Selected posting was deleted");
            s.select_account(3-account);
            const auto rows=s.current_ledger();
            check(rows.size()==(remove_other?0u:1u),"Other posting follows the chosen option");
            check(s.balance().units()==(remove_other?0:account==1?1000:-1000),"Other account has the exact balance");
            if(!remove_other)
                check(rows.front().draft.transaction.allocations().front().category==(account==2?"[Savings]":""),"Kept entry has the expected category");
            s.select_account(1);
            check(s.evidence("source")==evidence,"Imported evidence was retained");
            s.verify();
            s.select_account(account);
        };
        check_removed();
        const auto undo=s.preview_undo(s.action_head()->id,s.action_token());
        check(undo.accounts.size()==2,"Deletion Undo covers both accounts");
        s.undo_action("undo-delete",undo);
        for(const int restored:{1,2}){
            s.select_account(restored);
            check(s.current_ledger().size()==1 && s.balance().units()==(restored==1?-1000:1000),"One Undo restores both balances and postings");
            check(!s.transfers().front().link.unresolved && !s.transfers().front().link.destination_released,"Undo restores the live link");
        }
        s.verify();
        UndoPreview redo;redo.token=s.action_token();redo.action=s.redo_history().front();
        s.select_account(account);
        s.redo_action("redo-delete",redo);
        check_removed();
        if(!accepted && !remove_other){
            s.accept_all("accept-kept");
            s.select_account(3-account);
            check(s.committed_balance().units()==(account==1?1000:-1000),"A kept New entry can be accepted");
            s.verify();
        }
        test_session::close_reopen(s,path,"test");
        s.select_account(account);
        check_removed();
        if(!remove_other){
            s.select_account(3-account);
            const auto kept=s.current_ledger().front().identity;
            if(account==2){
                s.assign_categories("recategorize",{1,s.ledger_edit_generation(),"",{{kept,""}}},context);
                check(s.current_ledger().front().draft.transaction.allocations().front().category.empty(),"A kept imported destination can be recategorized");
                s.verify();
                s.undo_action("undo-category",s.preview_undo("recategorize",s.action_token()));
            }
            s.edit_transactions("delete-kept",selection_request(s,LedgerSelectionAction::remove,{kept}),context);
            check(s.current_ledger().empty(),"The kept posting can later be deleted on its own");
            s.verify();
        }
    }
    for(const bool accepted:{false,true}){
        auto s=ImportStore::create(dir/(accepted?"deletion-accepted":"deletion-new"),"test","Checking",cad,"2026-01-01");
        s.create_account(2,"Savings",cad,"2026-01-01");
        s.ingest("out","!Type:Bank\nD01/01/2026\nT-10.00\nPPayment\nL[Savings]\n^\nD02/01/2026\nT-3.00\nPCoffee\n^\n",qif::DateOrder::dmy);
        if(accepted)s.accept_all("accept",true);
        check(!s.transfers().empty() && !s.transfers().front().link.unresolved && !s.transfers().front().link.destination_released,"Imported transfer is linked");
        const auto origin_category=edit_row(s,{"out",0}).transaction.allocations().front().category;
        s.select_account(2);const auto other_balance=s.balance();const auto other_rows=s.current_ledger().size();s.select_account(1);
        auto linked_only=selection_request(s,LedgerSelectionAction::remove,{{"out",0}});
        OperationContext preview;bool refused=false;std::string message;
        try{s.edit_transactions("linked-only",linked_only,preview);}catch(const std::exception& error){refused=true;message=error.what();}
        check(refused && message=="These transactions are linked to other accounts. They stay in this account." && !s.review_outcome("linked-only") && s.balance().units()==-1300,"A linked transaction is not deleted");
        auto request=selection_request(s,LedgerSelectionAction::remove,{{"out",0},{"out",1}});request.delete_counterparts=true;
        auto stale=request;--stale.generation;refused=false;try{s.edit_transactions("stale",stale,preview);}catch(const storage::ImportError&){refused=true;}check(refused && !s.review_outcome("stale"),"Stale deletion rejects all changes");
        const auto summary=s.preview_deletion(request,preview);std::size_t removed=0;for(const auto& impact:summary.accounts)removed+=impact.removed;
        check(summary.skipped==1 && summary.links==0 && removed==1 && summary.accounts.size()==1 && summary.accounts.front().change.units()==300,"Preview deletes the ordinary transaction and leaves the link");
        OperationContext cancelled;cancelled.progress=[&](auto phase){if(phase=="Deleting selected transactions")cancelled.request();};
        bool stopped=false;try{s.edit_transactions("delete",request,cancelled);}catch(const OperationCancelled&){stopped=true;}
        check(stopped && !s.review_outcome("delete") && s.balance().units()==-1300 && !s.transfers().front().link.unresolved,"Cancellation deletes nothing and leaves the link");s.verify();
        OperationContext apply;s.edit_transactions("delete",request,apply);s.edit_transactions("delete",request,apply);
        check(s.balance().units()==-1000 && s.current_ledger().size()==1,"Coffee is deleted and the payment stays");
        check(edit_row(s,{"out",0}).transaction.allocations().front().category==origin_category && !s.transfers().front().link.unresolved,"The payment stays linked");
        s.select_account(2);check(s.balance()==other_balance && s.current_ledger().size()==other_rows,"The other account stays unchanged");
        s.verify();s.select_account(1);s.backup_to(dir/(accepted?"deletion-copy-accepted":"deletion-copy-new"),"test");
        auto reopened=ImportStore::open(dir/(accepted?"deletion-copy-accepted":"deletion-copy-new"),"test");reopened.undo_transaction_edit("undo","delete");reopened.verify();
        reopened.select_account(1);check(reopened.balance().units()==-1300 && reopened.current_ledger().size()==2 && !reopened.transfers().front().link.unresolved,"Undo restores the ordinary transaction and leaves the link");
        reopened.select_account(2);check(reopened.balance()==other_balance,"Undo does not change the other account");
    }
    auto s=ImportStore::create(dir/"manual-deletion","test","Checking",cad,"2026-01-01");s.create_account(2,"Savings",cad,"2026-01-01");
    TransferRequest manual{};manual.action=TransferAction::manual;manual.link="manual";manual.destination=2;manual.expected_sequence=s.transfer_sequence();manual.amount=Money(-1000,cad);manual.date="2026-01-01";s.apply_transfer("manual",manual);
    s.select_account(1);const auto origin=s.current_ledger().front().identity;s.ingest("plain",source("Coffee","-2.00"),qif::DateOrder::dmy);s.accept_all("accept",true);
    auto only=selection_request(s,LedgerSelectionAction::remove,{origin});OperationContext refused_context;bool refused=false;std::string message;
    try{s.edit_transactions("linked-only",only,refused_context);}catch(const std::exception& error){refused=true;message=error.what();}
    check(refused && message=="These transactions are linked to other accounts. They stay in this account." && s.balance().units()==-1200,"A manual transfer stays");
    auto request=selection_request(s,LedgerSelectionAction::remove,{origin,{"plain",0}});OperationContext apply;s.edit_transactions("delete",request,apply);s.verify();
    check(s.balance().units()==-1000,"Ordinary row is deleted from the manual transfer account");
    s.select_account(2);check(s.balance().units()==1000 && !s.transfers().front().link.unresolved,"Generated side stays linked");
    s.undo_transaction_edit("undo","delete");s.verify();s.select_account(1);check(s.balance().units()==-1200,"Undo restores the ordinary row beside the manual transfer");s.select_account(2);check(s.balance().units()==1000,"Undo leaves the generated side");
    std::cout<<"Linked rows stay, ordinary deletion, cancellation, retry and reopened Undo passed\n";
}
// Cross the former ceiling with both accepted and new transactions in one command.
void large_review_batch_tests(const std::filesystem::path& dir){
    constexpr int groups=2050;const Currency cad("CAD");
    auto s=ImportStore::create(dir/"large-review","test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));
    for(const auto* batchId:{"a","b"}){std::string rows="!Type:Bank\n";
        for(int i=0;i<groups;++i)rows+="D01/01/2026\nT-"+std::to_string(i+1)+"\nP"+batchId+std::to_string(i)+"\n^\n";
        s.ingest(batchId,rows,qif::DateOrder::dmy);}
    auto answers=batch_answers(s);check(answers.size()==groups,"2050 independent duplicate groups");const auto balance=s.balance();
    OperationContext cancel;int merged=0;cancel.progress=[&](auto phase){if(phase=="Merging selected matches" && ++merged==groups)cancel.request();};
    bool stopped=false;try{s.merge_review_batch("merge",answers,cancel);}catch(const OperationCancelled&){stopped=true;}
    check(stopped && merged==groups && !s.review_outcome("merge") && s.current_ledger().size()==2*groups && s.balance()==balance,"Large cancelled merge rolls back all groups");
    OperationContext apply;s.merge_review_batch("merge",answers,apply);s.merge_review_batch("merge",answers,apply);
    check(s.current_ledger().size()==groups && s.balance().units()*2==balance.units(),"Large batch merges exactly once");
    s.backup_to(dir/"large-review-backup","test");auto reopened=ImportStore::open(dir/"large-review-backup","test");reopened.undo_review("undo");reopened.verify();
    check(reopened.current_ledger().size()==2*groups && reopened.balance()==balance,"2050-group Undo survives reopen");
    std::cout<<"2050-group / 4100-row Review cancellation, retry and reopened Undo passed\n";
}
void large_selection_tests(const std::filesystem::path& dir){
    constexpr std::size_t count=4100;const Currency cad("CAD");
    const auto path=dir/"large-selection";Money balance(0,cad);
    {auto s=ImportStore::create(path,"test","Checking",cad,"2026-01-01");
    s.opening(0,"2026-01-01",Money(0,cad));
    std::vector<imports::Occurrence> ids;
    for(std::size_t part=0;part<2;++part){
        std::string rows="!Type:Bank\n";const auto batchId=part==0?"old":"new";
        for(std::size_t i=0;i<count/2;++i){const auto n=part*(count/2)+i;
            rows+="D01/01/2026\nT-"+std::to_string(n+1)+"\nPOriginal "+std::to_string(n)+"\n^\n";ids.push_back({batchId,i});}
        s.ingest(batchId,rows,qif::DateOrder::dmy);if(part==0)s.accept_all("accept",false);
    }
    balance=s.balance();
    const auto checkPayees=[&](bool renamed){for(std::size_t i=0;i<count;++i)check(edit_row(s,ids[i]).payee==(renamed?"Renamed":"Original "+std::to_string(i)),"Every selected payee matches");check(s.balance()==balance,"Exact balance preserved");};
    auto request=selection_request(s,LedgerSelectionAction::rename_payee,ids,"Renamed");
    OperationContext cancel;int writes=0;cancel.progress=[&](auto phase){if(phase=="Updating selected transactions" && ++writes==4097)cancel.request();};
    bool cancelled=false;try{s.edit_transactions("rename",request,cancel);}catch(const OperationCancelled&){cancelled=true;}
    check(cancelled && writes==4097 && !s.review_outcome("rename"),"Cancellation beyond old limit rolls back receipt and rows");checkPayees(false);
    OperationContext apply;s.edit_transactions("rename",request,apply);s.edit_transactions("rename",request,apply);checkPayees(true);
    auto bad=selection_request(s,LedgerSelectionAction::rename_payee,ids,"Invalid");bad.selected.push_back({"missing",0});
    bool refused=false;try{OperationContext c;s.edit_transactions("invalid",bad,c);}catch(const storage::ImportError&){refused=true;}
    check(refused && !s.review_outcome("invalid"),"Invalid last member rejects entire large command");checkPayees(true);
    OperationContext restore;s.edit_transactions("restore",selection_request(s,LedgerSelectionAction::restore_imported,ids),restore);checkPayees(false);
    s.undo_transaction_edit("undo-restore","restore");checkPayees(true);
    s.undo_transaction_edit("undo-rename","rename");checkPayees(false);
    std::vector<FieldOwnership> owners;for(const auto& id:ids)owners.push_back(edit_row(s,id).transaction.allocations().front().category_owner);
    const auto checkOwners=[&]{for(std::size_t i=0;i<count;++i)check(edit_row(s,ids[i]).transaction.allocations().front().category_owner==owners[i],"Category ownership restored for every row");};
    CategorySelection categories{s.account().identity,s.ledger_edit_generation(),"",{}};
    for(const auto& id:ids)categories.selected.push_back({id,{}});
    OperationContext categoryCancel;int assigned=0;categoryCancel.progress=[&](auto phase){if(phase=="Assigning transfers" && ++assigned==4097)categoryCancel.request();};
    cancelled=false;try{s.assign_categories("categories",categories,categoryCancel);}catch(const OperationCancelled&){cancelled=true;}
    check(cancelled && assigned==4097 && !s.review_outcome("categories"),"Large category cancellation rolls back");checkOwners();
    OperationContext categoryApply;s.assign_categories("categories",categories,categoryApply);s.assign_categories("categories",categories,categoryApply);
    for(const auto& id:ids)check(edit_row(s,id).transaction.allocations().front().category_owner==FieldOwnership::manual,"All categories assigned");
    s.undo_review("undo-categories");checkPayees(false);checkOwners();
    OperationContext remove;s.edit_transactions("remove",selection_request(s,LedgerSelectionAction::remove,ids),remove);
    check(s.current_ledger().empty() && s.balance().units()==0,"Large delete removes every row atomically");
    s.undo_transaction_edit("undo-remove","remove");check(s.current_ledger().size()==count,"Large delete Undo restores every row");checkPayees(false);
    std::cout<<"4100-row mutations, cancellation, retries and Undo checked; reopening for full history audit"<<std::endl;
    }
    OperationContext audit;std::string lastPhase;audit.progress=[&](auto phase){if(phase!=lastPhase){lastPhase=phase;std::cout<<"Reopen: "<<phase<<std::endl;}};
    auto reopened=ImportStore::open(path,"test",&audit);
    check(reopened.current_ledger().size()==count && reopened.balance()==balance,"Large command history survives reopen");
    std::cout<<"4100-row selection, cancellation, retry, restore, category, delete and Undo passed\n";
}
void selection_edit_faults(const std::filesystem::path& dir){
    fault_vfs::install();const Currency cad("CAD");const std::vector<imports::Occurrence> ids{{"old",0},{"new",0}};
    for(int mode=0;mode<4;++mode){
        const auto base=dir/("selection-base-"+std::to_string(mode));LedgerSelectionEdit request;
        {auto s=ImportStore::create(base,"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));s.ingest("old",source("Original old"),qif::DateOrder::dmy);s.accept_all("accept",false);s.ingest("new",source("Original new","-20"),qif::DateOrder::dmy);
            OperationContext seed;s.edit_transactions("seed",selection_request(s,LedgerSelectionAction::rename_payee,ids,"Edited"),seed);
            request=selection_request(s,mode<2?LedgerSelectionAction::rename_payee:LedgerSelectionAction::restore_imported,ids,mode<2?"Renamed":"");
            if(mode%2){OperationContext context;s.edit_transactions("edit",request,context);}}
        const auto apply=[&](ImportStore& s){if(mode%2)s.undo_transaction_edit("operation","edit");else{OperationContext context;s.edit_transactions("operation",request,context);}};
        const auto verify=[&](ImportStore& s,bool saved){s.verify();check(s.review_outcome("operation").has_value()==saved,"Receipt agrees with completion");for(std::size_t i=0;i<ids.size();++i){const auto applied=mode<2?"Renamed":i==0?"Original old":"Original new";check(edit_row(s,ids[i]).payee==((saved!=(mode%2!=0))?applied:"Edited"),"No partial selection writes");}};
        const int positions = fault_vfs::sweep(600, [&](int nth) {const auto trial=dir/"selection-trial";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);bool fired=false;
            {auto s=ImportStore::open(trial,"test");fault_vfs::arm(nth,nth%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{apply(s);}catch(...){if(!fault_vfs::fired)throw;}fired=fault_vfs::fired;fault_vfs::disarm();}
            {auto s=ImportStore::open(trial,"test");verify(s,s.review_outcome("operation").has_value());apply(s);apply(s);verify(s,true);}
            return fired;
        });
        check(positions>0,"Selection fault sweep completed");std::cout<<"Selection fault mode "<<mode<<": "<<positions<<" positions"<<std::endl;
        for(auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}){const auto trial=dir/"selection-crash";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);const auto child=fork();check(child>=0,"fork");if(child==0){try{auto s=ImportStore::open(trial,"test");s.observer([&](auto p){if(p==phase)_exit(71);});apply(s);_exit(72);}catch(...){_exit(73);}}int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71,"Selection crash boundary reached");auto s=ImportStore::open(trial,"test");verify(s,phase==storage::ImportPhase::after_commit);apply(s);verify(s,true);}
    }
}

void editor_tests(const std::filesystem::path& dir){
    const Currency cad("CAD");const imports::Occurrence id{"edit",0};
    for(int mode=0;mode<4;++mode){
        const bool committed=mode%2,ruled=mode>=2;
        const auto path=dir/("editor-"+std::to_string(mode));
        {auto s=ImportStore::create(path,"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));s.ingest(id.batch,source("Original"),qif::DateOrder::dmy);
            if(ruled){if(!s.rules_supported())continue;RuleDefinitionImage rule;rule.identity="payee";rule.label="Payee";rule.expression=".*";rule.actions.payee_template="Original";auto cat=s.preview_category_change({CategoryAction::create,"editor-category","Editor category",{},CategoryKind::leaf});s.apply_category_change("editor-category",cat.request,cat.catalog_revision);rule.actions.category="editor-category";OperationContext save;s.save_rules("rule",{{rule}},0,save);OperationContext preview;const auto p=s.preview_pending_rules({id.batch,0,{},false},preview);OperationContext apply;s.apply_pending_rules("apply-rule",{p.batch,p.batch_revision,p.ruleset_revision,p.catalog_revision,p.replace_manual},apply);}
            if(committed)s.accept_all("accept",false);
            const auto original=edit_row(s,id);auto edit=original;edit.payee="First";edit.payee_owner=FieldOwnership::manual;edit.payee_rule.reset();
            const auto revision=edit_revision(s,id);const auto token=edit_token(s,id);
            s.edit_transaction("first",id,revision,token,edit);s.edit_transaction("first",id,revision,token,edit);
            check(!s.review_sheet().can_undo && s.can_undo_transaction_edit("first"),"Edit has distinct Undo");
            bool refused=false;auto changed=edit;changed.payee="Conflicting retry";try{s.edit_transaction("first",id,revision,token,changed);}catch(...){refused=true;}check(refused,"Conflicting edit retry refused");
            edit=edit_row(s,id);auto parts=edit.transaction.allocations();parts[0].amount=Money(-1200,cad);parts.push_back({"Refund","",Money(200,cad)});edit.transaction=edit.transaction.corrected(Money(-1000,cad),parts);edit.manual_split_amounts=true;
            s.edit_transaction("split",id,edit_revision(s,id),edit_token(s,id),edit);check(edit_row(s,id).manual_split_amounts,"Manual split choice saved");s.verify();
            edit=edit_row(s,id);parts=edit.transaction.allocations();parts.erase(parts.begin());parts[0].amount=Money(-1000,cad);edit.transaction=edit.transaction.corrected(Money(-1000,cad),parts);s.edit_transaction("remove-source-split",id,edit_revision(s,id),edit_token(s,id),edit);s.undo_transaction_edit("undo-remove-source","remove-source-split");check(edit_row(s,id).transaction.allocations()[0].identity==original.transaction.allocations()[0].identity,"Undo restores removed source split identity");s.verify();
            s.undo_transaction_edit("undo-split","split");s.undo_transaction_edit("undo-split","split");
            check(!edit_row(s,id).manual_split_amounts && edit_row(s,id).transaction.allocations().size()==1 && s.can_undo_transaction_edit("first"),"Stack restores complete split edit");
            s.undo_transaction_edit("undo-first","first");check(edit_row(s,id).payee==original.payee && edit_row(s,id).payee_owner==original.payee_owner,"Undo restores value and ownership");s.verify();
            edit=edit_row(s,id);edit.remainder_allocation=edit.transaction.allocations()[0].identity;edit.manual_split_amounts=true;edit.payee="Persistent";edit.payee_owner=FieldOwnership::manual;edit.payee_rule.reset();s.edit_transaction("persist",id,edit_revision(s,id),edit_token(s,id),edit);s.backup_to(dir/("editor-backup-"+std::to_string(mode)),"test");
        }
        {auto s=ImportStore::open(path,"test");check(edit_row(s,id).remainder_allocation=="source-0" && edit_row(s,id).manual_split_amounts && edit_row(s,id).payee=="Persistent","Accepted edit and manual split choice survive restart");s.verify();if(committed){const auto history=s.committed_history(id);const auto op=history.back().operation;const auto p=s.preview_committed_change({ChangeKind::undo,id,{},op});s.apply_committed_change_with_catalog("history-undo",p.request,p.expected,p.preview_sequence,p.catalog_revision);check(edit_row(s,id).remainder_allocation.empty() && !edit_row(s,id).manual_split_amounts && edit_row(s,id).payee=="Original","Committed history Undo restores automatic split choice after restart");s.verify();}else{s.ingest("other",source("Other","-20"),qif::DateOrder::dmy);check(!s.can_undo_transaction_edit("persist"),"Other mutation blocks Undo");}}
        {auto s=ImportStore::open(dir/("editor-backup-"+std::to_string(mode)),"test");check(edit_row(s,id).remainder_allocation=="source-0" && edit_row(s,id).manual_split_amounts && edit_row(s,id).payee=="Persistent","Restored backup retains accepted edit and manual split choice");s.verify();}
    }
    // Editing the matched transaction does not require the duplicate decision again.
    {auto s=ImportStore::create(dir/"stale-edit","test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));s.ingest("target",source("Target"),qif::DateOrder::dmy);s.accept_all("accept",false);s.ingest("duplicate",source("Different payee"),qif::DateOrder::dmy);const imports::Occurrence target{"target",0},duplicate{"duplicate",0};s.decide(duplicate,edit_revision(s,duplicate),{imports::Disposition::duplicate,target});auto changed=edit_row(s,target);changed.payee="Corrected target";changed.payee_owner=FieldOwnership::manual;const auto p=s.preview_committed_change({ChangeKind::correct,target,changed,{}});s.apply_committed_change_with_catalog("correct",p.request,p.expected,p.preview_sequence,p.catalog_revision);check(!s.row(duplicate).review_stale,"Matched payee edit keeps the duplicate");auto edit=edit_row(s,duplicate);edit.payee="Edited duplicate";edit.payee_owner=FieldOwnership::manual;s.edit_transaction("edit",duplicate,edit_revision(s,duplicate),{},edit);check(!s.row(duplicate).review_stale,"Editing the duplicate keeps the decision");s.undo_transaction_edit("undo","edit");check(!s.row(duplicate).review_stale,"Undo keeps the duplicate decision");s.verify();}
    // Linked committed edits and their reversals include the counterpart.
    {auto s=ImportStore::create(dir/"linked-edit","test","Checking",cad,"2026-01-01");assignment_setup(s);auto requests=assignment_requests(s);OperationContext context;s.assign_transfer_batch("assign",requests,context);s.accept_all("accept",true);const imports::Occurrence linked{"out",0};auto before=edit_row(s,linked);auto edit=before;auto aa=edit.transaction.allocations();aa[0].amount=Money(-40000,cad);edit.transaction=edit.transaction.corrected(Money(-40000,cad),aa);s.edit_transaction("linked",linked,edit_revision(s,linked),edit_token(s,linked),edit);s.verify();s.undo_transaction_edit("undo-linked","linked");check(edit_row(s,linked).transaction.effective_total()==before.transaction.effective_total(),"Linked edit Undo restores amount");assignment_check(s,true);}
    {
        auto s=ImportStore::create(dir/"memo-review","test","Checking",cad,"2026-01-01");
        s.opening(0,"2026-01-01",Money(0,cad));
        s.ingest("payment",source("Payment","-10","Original memo"),qif::DateOrder::dmy);
        s.accept_all("accept");
        s.create_account(2,"Savings",cad,"2026-01-01");s.select_account(2);
        s.opening(0,"2026-01-01",Money(0,cad));
        s.ingest("deposit",source("Deposit","10"),qif::DateOrder::dmy);s.select_account(1);
        const imports::Occurrence payment{"payment",0};
        const auto check_card=[&](std::string_view memo,FieldOwnership owner) {
            const auto sheet=s.review_sheet();
            check(sheet.questions.size()==1 && sheet.questions.front().kind==ReviewKind::link,
                  "The transfer question is available");
            const auto& rows=sheet.questions.front().rows;
            const auto found=std::find_if(rows.begin(),rows.end(),[&](const auto& row){return row.identity==payment;});
            check(found!=rows.end() && found->draft.memo==memo && found->draft.memo_owner==owner,
                  "The card uses the current accepted memo and ownership");
            return sheet.generation;
        };
        const auto generation=check_card("Original memo",FieldOwnership::source);
        const auto change=[&](std::string operation,std::string memo) {
            auto edit=edit_row(s,payment);edit.memo=std::move(memo);edit.memo_owner=FieldOwnership::manual;
            s.edit_transaction(operation,payment,edit_revision(s,payment),edit_token(s,payment),edit);
        };
        change("edit-visible-memo","Edited memo");
        check(check_card("Edited memo",FieldOwnership::manual)>generation && !s.review_sheet().can_undo,
              "The refreshed card has a new generation and Undo belongs to the editor");
        s.undo_transaction_edit("undo-visible-memo","edit-visible-memo");
        check_card("Original memo",FieldOwnership::source);
        const LinkExclusion exclusion{"hide-memo","memo","Hidden memo",1,false,false};
        s.save_link_exclusion("new-exclusion",exclusion,s.review_sheet().generation);
        check_card("Original memo",FieldOwnership::source);
        change("edit-excluded-memo","Hidden memo");
        check(s.review_sheet().questions.empty(),"An accepted memo change applies the saved exclusion");
        s.undo_transaction_edit("undo-excluded-memo","edit-excluded-memo");
        check_card("Original memo",FieldOwnership::source);
        s.verify();
    }
}
void editor_faults(const std::filesystem::path& dir,bool memo_only=false){
    fault_vfs::install();const Currency cad("CAD");
    for(int mode=0;mode<(memo_only?4:6);++mode){const imports::Occurrence id{mode>=4?"out":"edit",0};const auto base=dir/("editor-base-"+std::to_string(mode));std::optional<imports::DraftRow> edit;std::optional<EntryToken> token;std::int64_t revision=0;
        {auto s=ImportStore::create(base,"test","Checking",cad,"2026-01-01");if(mode>=4){assignment_setup(s);auto requests=assignment_requests(s);OperationContext context;s.assign_transfer_batch("assign",requests,context);}else{s.opening(0,"2026-01-01",Money(0,cad));s.ingest(id.batch,source("Original"),qif::DateOrder::dmy);}if(mode>=2)s.accept_all("accept",mode>=4);edit=edit_row(s,id);if(memo_only){edit->memo="Changed memo";edit->memo_owner=FieldOwnership::manual;}else{edit->remainder_allocation=edit->transaction.allocations()[0].identity;edit->manual_split_amounts=true;edit->payee="Edited";edit->payee_owner=FieldOwnership::manual;}if(mode>=4){auto aa=edit->transaction.allocations();aa[0].amount=Money(-40000,cad);edit->transaction=edit->transaction.corrected(Money(-40000,cad),aa);}revision=edit_revision(s,id);token=edit_token(s,id);if(mode%2)s.edit_transaction("saved-edit",id,revision,token,*edit);}
        const auto apply=[&](ImportStore& s){if(mode%2)s.undo_transaction_edit("operation","saved-edit");else s.edit_transaction("operation",id,revision,token,*edit);};
        const auto verify=[&](ImportStore& s,bool complete){const bool edited=complete!=(mode%2!=0);if(memo_only)check(edit_row(s,id).memo==(edited?"Changed memo":""),"All-or-none memo edit");else check(edit_row(s,id).remainder_allocation==(edited?edit->remainder_allocation:std::string{}) && edit_row(s,id).manual_split_amounts==edited && edit_row(s,id).payee==(edited?"Edited":mode>=4?"One":"Original"),"All-or-none edit values and manual split choice");check(s.balance().units()==(mode>=4?(edited?-415639:-425639):-1000),"Exact balance after failure");if(mode>=4){s.select_account(2);check(s.balance().units()==425639,"Committed counterpart retained");s.select_account(1);}s.verify();};
        const int positions = fault_vfs::sweep(2000, [&](int nth) {const auto trial=dir/"editor-trial";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);bool fired;
            {auto s=ImportStore::open(trial,"test");(void)s.current_ledger();(void)s.review_sheet();fault_vfs::arm(nth,nth%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{apply(s);}catch(...){if(!fault_vfs::fired)throw;}fired=fault_vfs::fired;fault_vfs::disarm();if(memo_only)verify(s,s.review_outcome("operation").has_value());}
            {auto s=ImportStore::open(trial,"test");const bool complete=s.review_outcome("operation").has_value();verify(s,complete);apply(s);verify(s,true);}
            return fired;
        });
        check(positions>0,"Edit fault sweep completed");std::cout<<"Editor fault mode "<<mode<<": "<<positions<<" positions"<<std::endl;
        for(auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}){const auto trial=dir/"editor-crash";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);const auto child=fork();check(child>=0,"fork");if(child==0){try{auto s=ImportStore::open(trial,"test");(void)s.current_ledger();(void)s.review_sheet();s.observer([&](auto p){if(p==phase)_exit(71);});apply(s);_exit(72);}catch(...){_exit(73);}}int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71,"Edit crash boundary reached");auto s=ImportStore::open(trial,"test");verify(s,phase==storage::ImportPhase::after_commit);apply(s);verify(s,true);}
    }
}
// Forward duplicate references are valid only inside one atomic acceptance.
void acceptance_order_tests(const std::filesystem::path& dir) {
    const Currency cad("CAD");
    const auto optional_accounts=[](int mode){return mode==3?std::set<std::int64_t>{2}:std::set<std::int64_t>{};};
    const auto prepare=[&](const std::filesystem::path& path,int mode) {
        auto s=ImportStore::create(path,"test","Visa",cad,"2026-01-01");
        s.opening(0,"2026-01-01",Money(0,cad));
        const auto purchase=source("Market","-42.18"),refund=source("Refund","6.00");
        if(mode==3) {
            s.create_account(2,"Savings",cad,"2026-01-01");s.select_account(2);
            s.opening(0,"2026-01-01",Money(0,cad));s.select_account(1);
            s.ingest("first","!Type:Bank\nD01/01/2026\nT-42.18\nPPayment\nL[Savings]\n^\n",qif::DateOrder::dmy);
            check(s.acceptance_review().warnings.size()==1,"Generated transfer normally needs a bank match decision");
            check(s.acceptance_review(optional_accounts(mode)).warnings.empty(),"Listed waiting transfer does not require a warning override");
        } else if(mode==1) {
            s.ingest("first",purchase+source("Market groceries","-42.18").substr(11)+refund.substr(11),qif::DateOrder::dmy);
            ReviewAnswer merge;merge.generation=s.review_sheet().generation;merge.question="selected";merge.action=ReviewAction::merge;
            merge.selected={{"first",0},{"first",1}};merge.survivor=imports::Occurrence{"first",1};s.answer_review("merge",merge);
        } else {
            s.ingest("first",purchase+(mode==2?source("Household first","-20.00"):refund).substr(11),qif::DateOrder::dmy);
            s.ingest("second",source("Market groceries","-42.18")+(mode==2?source("Household second","-20.00").substr(11):""),qif::DateOrder::dmy);
            answer(s,"merge",ReviewAction::merge,{{"first",0},{"second",0}},imports::Occurrence{"second",0});
            if(mode==2)answer(s,"merge-reverse",ReviewAction::merge,{{"first",1},{"second",1}},imports::Occurrence{"first",1});
        }
        s.verify();check(s.acceptance_review().transactions==2,"Two survivors awaiting acceptance");
    };
    const auto inspect=[&](ImportStore& s,int mode,bool accepted) {
        s.verify();const auto amount=mode==3?-4218:mode==2?-6218:-3618;
        check(s.balance().units()==amount,"Acceptance keeps the exact balance");
        check(s.current_ledger().size()==(mode==3?1u:2u),"All transactions retained");
        check(s.committed_balance().units()==(accepted?amount:0),"Acceptance is all or nothing");
        check(s.acceptance_outcome("accept-order").has_value()==accepted,"Acceptance receipt agrees with financial state");
        check(s.acceptance_review().transactions==(accepted?0U:2U),"New count agrees with durable acceptance");
        if(mode==3){
            s.select_account(2);
            check(s.balance().units()==4218 && s.committed_balance().units()==(accepted?4218:0),"Generated transfer acceptance is atomic with origin");
            const auto values=s.transfers();
            check(values.size()==1 && values.front().link.destination.accepted_unmatched==accepted && !values.front().link.destination.attached_evidence,"Acceptance records the unmatched decision without bank evidence");
            s.select_account(1);
        }
    };
    const auto apply=[&](ImportStore& s,int mode) {
        const auto receipt=s.accept_all("accept-order",false,optional_accounts(mode));
        check(receipt.transactions==2 && receipt.failed_records==0 && !receipt.ignored_warnings,"Acceptance receipt counts survivors");
        const auto again=s.accept_all("accept-order",false,optional_accounts(mode));
        check(again.operation==receipt.operation && again.transactions==receipt.transactions && again.failed_records==receipt.failed_records && again.ignored_warnings==receipt.ignored_warnings,"Acceptance retry returns original receipt");
    };
    fault_vfs::install();
    for(int mode=0;mode<4;++mode) {
        std::cout<<"Acceptance ordering mode "<<mode<<std::endl;
        const auto base=dir/("acceptance-base-"+std::to_string(mode));prepare(base,mode);
        const auto completed=dir/("acceptance-complete-"+std::to_string(mode));
        std::filesystem::copy_file(base,completed);
        const auto backup=dir/("acceptance-backup-"+std::to_string(mode));
        {auto s=ImportStore::open(completed,"test");apply(s,mode);inspect(s,mode,true);s.backup_to(backup,"test");}
        for(const auto& path:{completed,backup}){auto s=ImportStore::open(path,"test");inspect(s,mode,true);apply(s,mode);inspect(s,mode,true);}
        const int positions = fault_vfs::sweep(2000, [&](int nth) {
            const auto trial=dir/"acceptance-fault";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);bool fired;
            {auto s=ImportStore::open(trial,"test");fault_vfs::arm(nth,nth%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{s.accept_all("accept-order",false,optional_accounts(mode));}catch(...){if(!fault_vfs::fired)throw;}fired=fault_vfs::fired;fault_vfs::disarm();}
            {auto s=ImportStore::open(trial,"test");inspect(s,mode,s.acceptance_outcome("accept-order").has_value());apply(s,mode);inspect(s,mode,true);}
            return fired;
        });
        check(positions>0,"Acceptance write failure sweep completed");
        std::cout<<"Acceptance ordering fault mode "<<mode<<": "<<positions<<" positions"<<std::endl;
        for(const auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}) {
            const auto trial=dir/"acceptance-crash";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);
            const auto child=fork();check(child>=0,"fork");
            if(child==0){try{auto s=ImportStore::open(trial,"test");s.observer([&](auto point){if(point==phase)_exit(71);});s.accept_all("accept-order",false,optional_accounts(mode));_exit(72);}catch(...){_exit(73);}}
            int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71,"Acceptance interruption reached durable boundary");
            auto s=ImportStore::open(trial,"test");inspect(s,mode,phase==storage::ImportPhase::after_commit);apply(s,mode);inspect(s,mode,true);
        }
    }
    // Two independent legacy publications must not gain the atomic-group
    // exception merely because the duplicate target is eventually accepted.
    const auto separate=dir/"acceptance-separate";prepare(separate,0);
    {
        auto s=ImportStore::open(separate,"test");
        for(const auto& id:{"first","second"}) {
            const auto batches=s.batches();
            const auto found=std::find_if(batches.begin(),batches.end(),[&](const auto& b){return b.id==id;});
            check(found!=batches.end(),"Separate publication batch exists");
            s.commit(id,found->revision,std::string("separate-")+id);
        }
        bool rejected=false;try{s.verify();}catch(const storage::ImportError& error){rejected=std::string(error.what()).find("Acceptance precedes its duplicate target")!=std::string::npos;}
        check(rejected,"Independent future acceptance cannot validate an earlier duplicate");
    }
    std::cout<<"Acceptance ordering passed\n";
}

void ledger_duplicate_faults(const std::filesystem::path& dir){
    fault_vfs::install();const Currency cad("CAD");
    for(int mode=0;mode<4;++mode){
        const bool all=mode&1,undo=mode&2;const auto base=dir/("duplicate-base-"+std::to_string(mode));ReviewAnswer request;
        {auto s=ImportStore::create(base,"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));
            s.ingest("old",source("Older A")+source("Older B").substr(11),qif::DateOrder::dmy);s.ingest("new",source("New"),qif::DateOrder::dmy);
            const auto sheet=s.review_sheet();request.question=sheet.questions.at(0).key;request.generation=sheet.generation;request.action=ReviewAction::separate;request.selected={{"new",0}};if(!all)request.selected.push_back({"old",0});
            if(undo)s.answer_review("answer",request);}
        const auto apply=[&](ImportStore& s){if(undo)s.undo_review("operation");else s.answer_review("operation",request);};
        const auto verify=[&](ImportStore& s,bool saved){s.verify();const bool resolved=undo?!saved:saved;const auto sheet=s.review_sheet();check(s.balance().units()==-3000 && s.current_ledger().size()==3,"Separate never changes financial totals");check(sheet.questions.size()==(resolved && all?0:1),"Separate questions are atomic");if(!sheet.questions.empty())check(sheet.questions[0].rows.size()==(resolved?2:3),"Pair preserves other candidates");};
        const int positions = fault_vfs::sweep(600, [&](int nth) {const auto trial=dir/"duplicate-trial";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);bool fired=false;
            {auto s=ImportStore::open(trial,"test");fault_vfs::arm(nth,nth%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{apply(s);}catch(...){if(!fault_vfs::fired)throw;}fired=fault_vfs::fired;fault_vfs::disarm();}
            {auto s=ImportStore::open(trial,"test");verify(s,s.review_outcome("operation").has_value());apply(s);apply(s);verify(s,true);}
            return fired;
        });
        check(positions>0,"Separate fault sweep completed");std::cout<<"Ledger duplicate fault mode "<<mode<<": "<<positions<<" positions"<<std::endl;
        for(auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}){const auto trial=dir/"duplicate-crash";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);const auto child=fork();check(child>=0,"fork");if(child==0){try{auto s=ImportStore::open(trial,"test");s.observer([&](auto p){if(p==phase)_exit(71);});apply(s);_exit(72);}catch(...){_exit(73);}}int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71,"Separate crash boundary reached");auto s=ImportStore::open(trial,"test");verify(s,phase==storage::ImportPhase::after_commit);apply(s);verify(s,true);}
        {auto s=ImportStore::open(base,"test");apply(s);s.backup_to(dir/"duplicate-backup","test");}
        {auto s=ImportStore::open(dir/"duplicate-backup","test");verify(s,true);}std::filesystem::remove(dir/"duplicate-backup");
    }
}

// Exercise the menu command with an older mapped import and a New payment
// that is eligible for a transfer suggestion until it gets a category.
auto category_cache_workload(const std::filesystem::path& dir,int count) {
    const Currency cad("CAD");
    const auto path=dir/("category-cache-"+std::to_string(count));
    auto s=ImportStore::create(path,"test","Checking",cad,"2026-01-01");
    s.opening(0,"2026-01-01",Money(0,cad));
    s.create_account(2,"Savings",cad,"2026-01-01");
    s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));s.select_account(1);
    s.apply_category_change("create-food",{CategoryAction::create,"food","Food",{},CategoryKind::leaf},0);
    std::string history="!Account\nNChecking\nTBank\n^\n!Type:Bank\n";
    for(int i=0;i<count;++i)history+="D01/01/2026\nT-1.00\nPStore "+std::to_string(i)+"\n^\n";
    history+="!Account\nNSavings\nTBank\n^\n"+source("Deposit","10.00");
    OperationContext capture,resume;
    s.prepare_import_group("history",history,qif::DateOrder::dmy,{{0,1,{}},{1,2,{}}},capture);
    s.resume_import_group("history",resume);
    s.accept_all("accept");
    s.select_account(1);
    s.ingest("new",source("Payment"),qif::DateOrder::dmy);
    const imports::Occurrence payment{"new",0};
    const CategorySelection selection{1,s.ledger_edit_generation(),"food",{{payment,"source-0"}}};
    const auto check_view=[&](bool assigned){
        const auto sheet=s.review_sheet();
        check(assigned ? sheet.questions.empty() :
              sheet.questions.size()==1 && sheet.questions.front().kind==ReviewKind::link,
              "The category controls the transfer suggestion");
        const auto ledger=s.current_ledger();
        check(ledger.size()==static_cast<std::size_t>(count+1) && s.balance()==Money(-100*count-1000,cad),
              "Category assignment preserves membership and balance");
        for(const auto& row:ledger){
            const auto& part=row.draft.transaction.allocations().front();
            check(row.committed==(row.identity!=payment) && part.category==(assigned && row.identity==payment?"Food":""),
                  "Only the New payment changes category");
        }
        check(s.acceptance_review().transactions==1 && !s.transaction_accepted(payment),"Payment stays New");
    };
    check_view(false);
    const auto statements=[]{
        const auto snapshot=diagnostics::Collector::instance().snapshot();
        return snapshot.metrics[static_cast<unsigned>(diagnostics::Code::statement_prepare)].calls+
               snapshot.metrics[static_cast<unsigned>(diagnostics::Code::statement_reuse)].calls;
    };
    const auto before=statements();
    OperationContext apply;
    s.assign_categories("categorize",selection,apply);
    check_view(true);
    const auto calls=statements()-before;
    s.assign_categories("categorize",selection,apply);
    s.undo_action("undo-category",s.preview_undo("categorize",s.action_token()));
    check_view(false);
    UndoPreview redo;redo.token=s.action_token();redo.action=s.redo_history().at(0);
    s.redo_action("redo-category",redo);
    check_view(true);
    test_session::close_reopen(s,path,"test");
    check_view(true);s.verify();
    return calls;
}
void category_refresh_tests(const std::filesystem::path& dir,bool measured){
    const Currency cad("CAD");
    const auto path=dir/"category-refresh";
    auto s=ImportStore::create(path,"test","Checking",cad,"2026-01-01");
    s.opening(0,"2026-01-01",Money(0,cad));
    s.create_account(2,"Savings",cad,"2026-01-01");
    s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));s.select_account(1);
    s.apply_category_change("create-food",{CategoryAction::create,"food","Food",{},CategoryKind::leaf},0);
    const auto file="!Account\nNChecking\nTBank\n^\n"+source("One","-15")+source("Two","-20").substr(11)+
        source("Payment").substr(11)+"!Account\nNSavings\nTBank\n^\n"+source("Deposit","10");
    OperationContext capture,resume;
    s.prepare_import_group("group",file,qif::DateOrder::dmy,{{0,1,{}},{1,2,{}}},capture);
    s.resume_import_group("group",resume);s.select_account(1);
    const imports::Occurrence first{"group-account-0",0},second{first.batch,1},payment{first.batch,2};
    const auto initial=s.review_sheet();
    check(initial.questions.size()==1 && initial.questions.front().kind==ReviewKind::link,"One unrelated transfer suggestion");
    const auto calls=[](diagnostics::Code code){
        return diagnostics::Collector::instance().snapshot().metrics[static_cast<unsigned>(code)].calls;
    };
    const auto check_refresh=[&](auto save,bool menu){
        const auto before=s.review_sheet().generation;
        const auto scans=calls(diagnostics::Code::review_refresh);
        save();
        const auto prepares=calls(diagnostics::Code::statement_prepare);
        const auto sheet=s.review_sheet();
        if(measured)check(calls(diagnostics::Code::review_refresh)==scans && calls(diagnostics::Code::statement_prepare)==prepares,
                          "An unrelated edit reuses readiness and Review");
        check(sheet.generation>before && sheet.generation==s.ledger_edit_generation() && sheet.can_undo==menu &&
              sheet.questions.size()==1 && sheet.questions.front().key==initial.questions.front().key,
              "Review retains the other question and refreshes generation and Undo");
        const auto group=s.import_groups().at(0);
        check(group.unresolved==0 && group.accounts.at(0).reviewed_change==Money(-4500,cad) &&
              group.accounts.at(1).reviewed_change==Money(1000,cad) && s.acceptance_review().transactions==4,
              "Both mapped accounts retain their reviewed amounts");
    };
    const auto assign=[&](std::string_view operation,const imports::Occurrence& id,std::string category){
        OperationContext context;
        s.assign_categories(operation,{1,s.ledger_edit_generation(),category,{{id,"source-0"}}},context);
    };
    check_refresh([&]{
        auto draft=edit_row(s,first);
        draft.payee="Edited";draft.payee_owner=FieldOwnership::manual;
        const auto saved=s.edit_transaction("edit-payee",first,edit_revision(s,first),{},draft);
        check(saved.ledger_update && saved.ledger_update->identity==first &&
              saved.ledger_update->draft.payee=="Edited" && saved.ledger_update->draft.payee_owner==FieldOwnership::manual,
              "The editor returns the saved payee and ownership");
    },false);
    check_refresh([&]{
        OperationContext context;
        const auto request=selection_request(s,LedgerSelectionAction::rename_payee,{first},"Renamed");
        const auto saved=s.edit_transactions("rename-payee",request,context);
        check(saved.ledger_update && saved.ledger_update->draft.payee=="Renamed" && s.row(first).source.payee=="One",
              "Set payee updates the draft while preserving the imported payee");
    },false);
    check_refresh([&]{assign("menu",first,"food");},true);
    check_refresh([&]{
        auto draft=edit_row(s,second);
        auto parts=draft.transaction.allocations();
        parts.front().category="Food";parts.front().category_binding=CategoryBinding{"food",s.category_catalog().revision};
        parts.front().category_owner=FieldOwnership::manual;
        draft.transaction=draft.transaction.corrected(Money(-2000,cad),std::move(parts));
        s.edit_transaction("inline",second,edit_revision(s,second),{},draft);
    },false);
    const auto rename_payment=[&](std::string_view operation,std::string payee){
        auto draft=edit_row(s,payment);
        draft.payee=std::move(payee);draft.payee_owner=FieldOwnership::manual;
        s.edit_transaction(operation,payment,edit_revision(s,payment),{},draft);
    };
    rename_payment("opening","Opening Balance");
    check(s.review_sheet().questions.empty(),"An opening payee removes the transfer suggestion");
    rename_payment("payment","Card payment");
    check(s.review_sheet().questions.size()==1,"Renaming an opening payee restores the suggestion");
    const LinkExclusion exclusion{"payee-exclusion","payee","Hide this",1,false,false};
    s.save_link_exclusion("exclude-payee",exclusion,s.review_sheet().generation);
    check(s.review_sheet().questions.size()==1,"The exclusion does not yet apply");
    rename_payment("hide","Hide this");
    check(s.review_sheet().questions.empty(),"An edited payee can hide a suggestion");
    rename_payment("show","Visible");
    check(s.review_sheet().questions.size()==1,"A payee correction reveals an excluded suggestion");
    assign("remove-suggestion",payment,"food");
    check(s.review_sheet().questions.empty(),"Categorizing a candidate removes the suggestion");
    assign("restore-suggestion",payment,"");
    check(s.review_sheet().questions.size()==1 && s.review_sheet().questions.front().key==initial.questions.front().key,
          "Clearing the category restores the suggestion");
    assign("final-category",payment,"food");
    check(s.accept_all("accept").transactions==4,"Accept publishes the current drafts");
    const auto verify_saved=[&]{
        for(const auto& id:{first,second,payment}){
            const auto draft=edit_row(s,id);
            const auto& part=draft.transaction.allocations().front();
            check(s.transaction_accepted(id) && part.category=="Food" && part.category_binding &&
                  part.category_binding->identity=="food" && part.category_owner==FieldOwnership::manual,
                  "Accepted categories preserve binding and ownership");
        }
        check(edit_row(s,first).payee=="Renamed" && edit_row(s,payment).payee=="Visible",
              "Accept retains both payee edits");
        check(s.review_sheet().questions.empty() && s.balance()==Money(-4500,cad),"Accepted balance and Review agree");
    };
    verify_saved();test_session::close_reopen(s,path,"test");verify_saved();s.verify();

    // A New row can itself be the target of another import's duplicate decision.
    const imports::Occurrence target{"target",0},duplicate{"duplicate",0};
    s.ingest(target.batch,source("First","-123"),qif::DateOrder::dmy);
    s.ingest(duplicate.batch,source("Later","-123"),qif::DateOrder::dmy);
    s.decide(duplicate,edit_revision(s,duplicate),{imports::Disposition::duplicate,target});
    (void)s.review_sheet();
    const auto scans=calls(diagnostics::Code::review_refresh);
    assign("change-target",target,"food");
    if(measured)check(calls(diagnostics::Code::review_refresh)>scans,"Revalidate a dependent duplicate");
    const auto dependent=s.row(duplicate);
    check(!dependent.review_stale && dependent.decision.duplicate_of==target && s.acceptance_review().transactions==1 &&
          s.balance()==Money(-16800,cad),"The matched download stays excluded and its target remains New");
    auto edited=edit_row(s,target);
    edited.payee="New name";edited.payee_owner=FieldOwnership::manual;
    check(!s.edit_transaction("rename-target",target,edit_revision(s,target),{},edited).ledger_update &&
          !s.row(duplicate).review_stale && s.row(duplicate).decision.duplicate_of==target,
          "A payee edit revalidates dependent duplicates against the original");
    s.verify();
}
void payee_refresh_tests(const std::filesystem::path& dir){
    const Currency cad("CAD");
    auto s=ImportStore::create(dir/"payee-refresh","test","Checking",cad,"2026-01-01");
    s.opening(0,"2026-01-01",Money(0,cad));
    const imports::Occurrence id{"payment",0};
    s.ingest(id.batch,source("Original"),qif::DateOrder::dmy);
    const auto revision=edit_revision(s,id);
    auto draft=edit_row(s,id);
    draft.payee="Changed";draft.payee_owner=FieldOwnership::manual;
    for(const auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}){
        const auto generation=s.review_sheet().generation;
        bool interrupted=false;
        s.observer([&](auto at){if(at==phase){interrupted=true;throw std::runtime_error("Synthetic interruption");}});
        try{s.edit_transaction("edit",id,revision,{},draft);}catch(const std::exception&){}
        s.observer({});
        const bool durable=phase==storage::ImportPhase::after_commit;
        const auto ledger=s.current_ledger();
        check(interrupted && s.review_outcome("edit").has_value()==durable &&
              (s.review_sheet().generation>generation)==durable && ledger.size()==1 &&
              ledger.front().draft.payee==(durable?"Changed":"Original") &&
              ledger.front().draft.payee_owner==(durable?FieldOwnership::manual:FieldOwnership::source) &&
              s.balance()==Money(-1000,cad),"Saved payee, ownership and Review agree after interruption");
    }
    check(!s.edit_transaction("edit",id,revision,{},draft).ledger_update,"An editor retry cannot publish an old draft");
    s.undo_transaction_edit("undo-edit","edit");
    check(edit_row(s,id).payee=="Original","Undo after retry restores the imported payee");

    const imports::Occurrence repeated{"repeated",0};
    s.ingest(repeated.batch,"!Type:Bank\nD02/01/2026\nT-5\nPTEST SHOP\nTEST SHOP\nTEST SHOP\n^\n",qif::DateOrder::dmy);
    check(s.review_sheet().questions.size()==1 && s.current_ledger().at(1).repeated_payee,"Repeated payee starts with a warning");
    OperationContext context;
    const auto rename=selection_request(s,LedgerSelectionAction::rename_payee,{repeated},"TEST SHOP");
    check(!s.edit_transactions("confirm",rename,context).ledger_update && s.review_sheet().questions.empty() &&
          !s.current_ledger().at(1).repeated_payee,"Same-text manual ownership clears the warning and refreshes the ledger");
    s.undo_transaction_edit("undo-confirm","confirm");
    check(s.review_sheet().questions.size()==1 && s.current_ledger().at(1).repeated_payee,"Undo restores the warning");
    s.verify();
}
auto duplicate_group_workload(const std::filesystem::path& dir,int extra) {
    const Currency cad("CAD");
    const auto path=dir/("duplicate-group-"+std::to_string(extra));
    auto s=ImportStore::create(path,"test","Checking",cad,"2026-01-01");
    s.opening(0,"2026-01-01",Money(0,cad));
    const auto mapped=[&](const std::string& id,const std::string& bytes,const char* format){
        OperationContext capture,resume;
        s.prepare_import_group(id,bytes,qif::DateOrder::dmy,{{0,1,{}}},capture,format);
        s.resume_import_group(id,resume);
        s.select_account(1);
    };
    auto history=source("Original");
    for(int i=0;i<extra;++i)history+="D02/01/2026\nT-1.00\nPUnrelated "+std::to_string(i)+"\n^\n";
    mapped("history",history,"qif");
    s.accept_all("accept");
    const imports::Occurrence kept{"history-account-0",0},incoming{"download-account-0",0};
    mapped("download",
        "OFXHEADER:100\nDATA:OFXSGML\nVERSION:102\nSECURITY:NONE\nENCODING:USASCII\nCHARSET:1252\n"
        "COMPRESSION:NONE\nOLDFILEUID:NONE\nNEWFILEUID:NONE\n\n<OFX>\n<BANKMSGSRSV1><STMTTRNRS><TRNUID>1"
        "<STATUS><CODE>0<SEVERITY>INFO</STATUS><STMTRS><CURDEF>CAD\n<BANKACCTFROM><BANKID>999<ACCTID>1001"
        "<ACCTTYPE>CHECKING</BANKACCTFROM><BANKTRANLIST><STMTTRN><TRNTYPE>DEBIT<DTPOSTED>20260101"
        "<TRNAMT>-10.00<FITID>SYNTHETIC-1<NAME>Different</STMTTRN></BANKTRANLIST></STMTRS></STMTTRNRS>"
        "</BANKMSGSRSV1>\n</OFX>\n","ofx");
    const auto check_view=[&](bool unanswered,bool merged){
        const auto old=s.import_group_outcome("history").value();
        const auto recent=s.import_group_outcome("download").value();
        check(old.accounts.at(0).reviewed_change==Money(-1000-100*extra,cad),"Accepted import keeps its original total");
        check(unanswered || recent.accounts.at(0).reviewed_change==Money(merged?0:-1000,cad),"New import recalculates its reviewed total");
        check(s.committed_entry(kept).source.associated_fitid==(merged?"SYNTHETIC-1":""),"Bank ID follows the saved merge");
        check(s.balance()==Money((merged?-1000:-2000)-100*extra,cad),"Duplicate decision keeps the exact balance");
        check(s.review_sheet().questions.size()==(unanswered?1U:0U),"Duplicate question agrees with the decision");
    };
    const auto statements=[]{
        const auto snapshot=diagnostics::Collector::instance().snapshot();
        return snapshot.metrics[static_cast<unsigned>(diagnostics::Code::statement_prepare)].calls+
               snapshot.metrics[static_cast<unsigned>(diagnostics::Code::statement_reuse)].calls;
    };
    check_view(true,false);
    const auto before=statements();
    answer(s,"merge",ReviewAction::merge,{kept,incoming},kept);check_view(false,true);
    s.undo_review("undo-merge");check_view(true,false);
    answer(s,"separate",ReviewAction::separate,{incoming,kept});check_view(false,false);
    s.undo_review("undo-separate");check_view(true,false);
    const auto calls=statements()-before;
    s.observer([](auto phase){if(phase==storage::ImportPhase::before_commit)throw std::runtime_error("Rollback");});
    bool refused=false;
    try{answer(s,"retry",ReviewAction::merge,{kept,incoming},kept);}catch(...){refused=true;}
    s.observer({});
    check(refused && !s.review_outcome("retry"),"Rolled back merge has no receipt");check_view(true,false);
    answer(s,"retry",ReviewAction::merge,{kept,incoming},kept);check_view(false,true);
    test_session::close_reopen(s,path,"test");
    check_view(false,true);s.verify();
    return calls;
}
void ledger_cache_tests(const std::filesystem::path& dir){
    const bool measured=diagnostics::Collector::instance().enable();
    const auto short_history=duplicate_group_workload(dir,2);
    const auto long_history=duplicate_group_workload(dir,130);
    if(measured)check(long_history<short_history+128,"Duplicate decisions and Undo reread unrelated accepted imports");
    payee_refresh_tests(dir);
    category_refresh_tests(dir,measured);
    const auto small=category_cache_workload(dir,2);
    const auto large=category_cache_workload(dir,130);
    // Allow fixed query overhead but catch even one extra lookup per old entry.
    if(measured)check(large<small+128,"Category assignment reread unchanged accepted entries");
    const Currency cad("CAD");auto s=ImportStore::create(dir/"ledger-cache","test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));
    s.ingest("old",source("First")+source("Unrelated","-20").substr(11),qif::DateOrder::dmy);s.accept_all("accept");s.ingest("new",source("Download"),qif::DateOrder::dmy);
    const auto check_current=[&]{
        const auto ledger=s.current_ledger();for(const auto& row:ledger)if(row.committed){const auto expected=s.committed_entry(row.identity).current.draft;const auto& actual=row.draft;
            check(actual.date==expected.date && actual.payee==expected.payee && actual.memo==expected.memo && actual.transaction.effective_total()==expected.transaction.effective_total() && actual.transaction.original_imported_amount()==expected.transaction.original_imported_amount(),"Cached ledger agrees with authoritative entry");
            check(actual.payee_owner==expected.payee_owner && actual.memo_owner==expected.memo_owner && actual.payee_rule==expected.payee_rule && actual.memo_rule==expected.memo_rule && actual.manual_split_amounts==expected.manual_split_amounts && actual.remainder_allocation==expected.remainder_allocation,"Cached edit metadata agrees");
            const auto& aa=actual.transaction.allocations();const auto& bb=expected.transaction.allocations();check(aa.size()==bb.size(),"Cached split count agrees");for(std::size_t i=0;i<aa.size();++i)check(aa[i].amount==bb[i].amount && aa[i].identity==bb[i].identity && aa[i].category==bb[i].category && aa[i].memo==bb[i].memo && aa[i].category_binding==bb[i].category_binding,"Cached allocations agree");
        }
    };
    check_current();answer(s,"merge",ReviewAction::merge,{{"old",0},{"new",0}});check_current();s.undo_review("undo-merge");check_current();
    answer(s,"separate",ReviewAction::separate,{{"old",0},{"new",0}});check_current();s.undo_review("undo-separate");check_current();
    auto edit=edit_row(s,{"old",1});edit.payee="Changed unrelated row";edit.memo="Changed memo";
    s.edit_transaction("edit",{"old",1},edit_revision(s,{"old",1}),edit_token(s,{"old",1}),edit);check_current();
    s.undo_transaction_edit("undo-edit","edit");check_current();
    bool refused=false;s.observer([](auto phase){if(phase==storage::ImportPhase::before_commit)throw std::runtime_error("Injected rollback");});
    try{answer(s,"failed",ReviewAction::merge,{{"old",0},{"new",0}});}catch(...){refused=true;}s.observer({});check(refused,"Rollback injected");check_current();
    answer(s,"retry",ReviewAction::merge,{{"old",0},{"new",0}});check_current();s.verify();check_current();
    s.backup_to(dir/"cached-backup","test");auto cold=ImportStore::open(dir/"cached-backup","test");check(cold.current_ledger().size()==s.current_ledger().size() && cold.balance()==s.balance(),"Restored backup agrees with warm ledger");cold.verify();
}
void ledger_duplicate_tests(const std::filesystem::path& dir) {
    const Currency cad("CAD");
    auto store=ImportStore::create(dir/"ledger-duplicates","test","Checking",cad,"2026-01-01");
    store.opening(0,"2026-01-01",Money(0,cad));
    store.ingest("old",source("Older A")+source("Older B").substr(11),qif::DateOrder::dmy);
    store.ingest("new",source("New"),qif::DateOrder::dmy);
    auto sheet=store.review_sheet();check(sheet.questions.size()==1,"Ambiguous duplicate group");
    const auto newer=std::find_if(sheet.questions[0].rows.begin(),sheet.questions[0].rows.end(),[](const auto& r){return r.identity.batch=="new";});
    check(newer!=sheet.questions[0].rows.end() && newer->duplicate_candidates.size()==2,"Only direct candidates are exposed");
    ReviewAnswer separate;separate.question=sheet.questions[0].key;separate.generation=sheet.generation;separate.action=ReviewAction::separate;separate.selected={{"new",0},{"old",0}};
    store.answer_review("pair-no",separate);store.answer_review("pair-no",separate);
    sheet=store.review_sheet();check(sheet.questions.size()==1 && sheet.questions[0].rows.size()==2,"Rejecting a pair retains the other candidate");
    check(store.row({"new",0}).decision.disposition==imports::Disposition::unresolved,"Other candidate remains unresolved");store.verify();
    auto changed=separate;changed.selected={{"new",0},{"old",1}};bool refused=false;try{store.answer_review("pair-no",changed);}catch(...){refused=true;}check(refused,"Changed pair retry is rejected");
    store.undo_review("undo-pair");check(store.review_sheet().questions[0].rows.size()==3,"Undo restores all candidates");store.verify();
    separate.generation=store.review_sheet().generation;separate.selected={{"new",0}};
    store.answer_review("none",separate);check(store.review_sheet().questions.empty(),"None rejects source candidates without inventing older comparisons");check(store.balance().units()==-3000,"Separate preserves balance");store.verify();
    store.undo_review("undo-none");check(store.review_sheet().questions[0].rows.size()==3,"Undo none restores ambiguity");
    answer(store,"merge-old",ReviewAction::merge,{{"new",0},{"old",0}});
    check(store.current_ledger().size()==2 && store.row({"new",0}).decision.duplicate_of==imports::Occurrence{"old",0},"Unique earlier import survives automatically");store.verify();
    store.undo_review("undo-merge");check(store.current_ledger().size()==3,"Merge Undo restores duplicate");store.verify();
    auto remainder=ImportStore::create(dir/"ledger-remainder","test","Checking",cad,"2026-01-01");
    remainder.opening(0,"2026-01-01",Money(0,cad));
    remainder.ingest("a",source("Original")+source("Original").substr(11)+source("Original").substr(11),qif::DateOrder::dmy);
    remainder.ingest("b",source("Other")+source("Other").substr(11),qif::DateOrder::dmy);
    answer(remainder,"partial",ReviewAction::merge,{{"b",0},{"b",1}},imports::Occurrence{"b",0});
    check(remainder.review_sheet().questions.at(0).rows.size()==3,"Three clean rows remain after partial Merge");
    answer(remainder,"partial-no",ReviewAction::separate,{{"a",0},{"a",1}});
    check(remainder.review_sheet().questions.at(0).rows.size()==3,"Pair rejection preserves clean remainder comparisons");
    answer(remainder,"remainder-none",ReviewAction::separate,{{"a",2}});
    check(remainder.review_sheet().questions.empty(),"All remaining edges answered without orphan correction tasks");remainder.verify();
    remainder.undo_review("undo-remainder-none");check(remainder.review_sheet().questions.at(0).rows.size()==3,"Undo restores clean remainder edges");remainder.verify();
    auto linked=ImportStore::create(dir/"ledger-linked","test","Checking",cad,"2026-01-01");
    linked.opening(0,"2026-01-01",Money(0,cad));linked.create_account(2,"Visa",cad,"2026-01-01");
    linked.ingest("linked-old",source("Payment"),qif::DateOrder::dmy);
    TransferRequest request{};request.action=TransferAction::from_draft;request.link="payment";request.origin=imports::Occurrence{"linked-old",0};request.allocation="source-0";request.destination=2;request.expected_sequence=linked.transfer_sequence();linked.apply_transfer("link",request);
    linked.ingest("download",source("Bank payment"),qif::DateOrder::dmy);
    answer(linked,"merge-linked",ReviewAction::merge,{{"download",0},{"linked-old",0}});
    check(linked.row({"download",0}).decision.duplicate_of==imports::Occurrence{"linked-old",0},"Linked established transaction survives");
    check(linked.transfers().size()==1 && linked.balance().units()==-1000,"Account link and balance survive Merge");linked.verify();linked.undo_review("undo-linked");linked.verify();
}
void selection_memo_tests(const std::filesystem::path& dir){
    const Currency cad("CAD");
    auto s=ImportStore::create(dir/"memo","test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));
    const std::string rows=
        "!Type:Bank\nD01/01/2026\nT-10.00\nPAlpha\nMBank note\nSFees\nESplit note\n$-4.00\nSFood\nESecond note\n$-6.00\n^\n"
        "D02/01/2026\nT-3.00\nPBlank\n^\n"
        "D03/01/2026\nT-4.00\nPKept\nMKeep me\n^\n"
        "D04/01/2026\nT-5.00\nPSpaces\nM   \n^\n";
    s.ingest("old",rows.substr(0,rows.find("D03/01/2026")),qif::DateOrder::dmy);s.accept_all("accept",false);
    s.ingest("new",std::string("!Type:Bank\n")+rows.substr(rows.find("D03/01/2026")),qif::DateOrder::dmy);
    const std::vector<imports::Occurrence> ids{{"old",0},{"old",1},{"new",0},{"new",1}};
    const auto original=[&]{std::vector<imports::DraftRow> rows;for(const auto& id:ids)rows.push_back(edit_row(s,id));return rows;}();
    check(original[0].memo=="Bank note" && original[0].transaction.allocations().at(0).memo=="Split note" && original[0].transaction.allocations().at(1).memo=="Second note","Split memos stay distinct from the transaction memo");
    check(original[1].memo.empty() && original[2].memo=="Keep me" && original[3].memo=="   ","Blank and whitespace memos are distinct");
    const auto balances=[&]{return std::pair{s.committed_balance(),*s.projected_balance()};};
    const auto money=balances();
    const auto same_money=[&]{const auto now=balances();check(now.first==money.first && now.second==money.second,"Memo edits preserve balances");};
    const auto splits_held=[&]{for(std::size_t i=0;i<ids.size();++i){const auto& before=original[i].transaction.allocations();const auto after=edit_row(s,ids[i]).transaction.allocations();check(before.size()==after.size(),"Split count preserved");for(std::size_t n=0;n<before.size();++n)check(before[n].memo==after[n].memo && before[n].amount==after[n].amount && before[n].category==after[n].category,"Split memo, amount and category preserved");check(edit_row(s,ids[i]).payee==original[i].payee && edit_row(s,ids[i]).date==original[i].date,"Payee and date preserved");}};
    OperationContext context;
    auto fill=memo_request(s,ids,"Shared",false);
    s.edit_transactions("fill",fill,context);s.edit_transactions("fill",fill,context);
    check(edit_row(s,ids[0]).memo=="Bank note" && edit_row(s,ids[0]).memo_owner==FieldOwnership::source,"Existing memo stays when overwrite is off");
    check(edit_row(s,ids[2]).memo=="Keep me" && edit_row(s,ids[2]).memo_owner==FieldOwnership::source,"A second existing memo stays");
    check(edit_row(s,ids[1]).memo=="Shared" && edit_row(s,ids[1]).memo_owner==FieldOwnership::manual && !edit_row(s,ids[1]).memo_rule,"A blank memo is set and becomes manual");
    check(edit_row(s,ids[3]).memo=="Shared" && edit_row(s,ids[3]).memo_owner==FieldOwnership::manual,"Whitespace-only memo counts as blank");
    check(s.action_head() && s.action_head()->label=="Set memo","Set memo is one Undo action");
    same_money();splits_held();
    auto changed=fill;changed.memo="Changed retry";bool refused=false;try{s.edit_transactions("fill",changed,context);}catch(...){refused=true;}
    check(refused && edit_row(s,ids[1]).memo=="Shared","A changed retry is rejected");
    s.backup_to(dir/"memo-backup","test");
    {auto reopened=ImportStore::open(dir/"memo-backup","test");reopened.verify();check(edit_row(reopened,ids[1]).memo=="Shared" && edit_row(reopened,ids[0]).memo=="Bank note","Set memo survives reopen");reopened.undo_transaction_edit("reopen-undo","fill");reopened.verify();check(edit_row(reopened,ids[1]).memo.empty() && edit_row(reopened,ids[3]).memo=="   " && edit_row(reopened,ids[1]).memo_owner==FieldOwnership::source,"Reopened Undo restores blank and whitespace memos");}
    s.undo_transaction_edit("undo-fill","fill");
    for(std::size_t i=0;i<ids.size();++i)check(edit_row(s,ids[i]).memo==original[i].memo && edit_row(s,ids[i]).memo_owner==original[i].memo_owner,"Undo restores every transaction memo and its ownership");
    splits_held();s.verify();
    const auto head=s.action_head()->id;
    auto noop=memo_request(s,{ids[0],ids[2]},"Nope",false);
    s.edit_transactions("noop",noop,context);
    check(s.action_head()->id==head && edit_row(s,ids[0]).memo=="Bank note" && edit_row(s,ids[2]).memo=="Keep me","Leaving every existing memo unchanged adds no Undo");
    auto all=memo_request(s,ids,"Shared",true);
    s.edit_transactions("overwrite",all,context);
    for(const auto& id:ids){const auto row=edit_row(s,id);check(row.memo=="Shared" && row.memo_owner==FieldOwnership::manual && !row.memo_rule,"Overwrite sets every transaction memo manually");}
    splits_held();same_money();
    s.undo_transaction_edit("undo-overwrite","overwrite");
    for(std::size_t i=0;i<ids.size();++i)check(edit_row(s,ids[i]).memo==original[i].memo && edit_row(s,ids[i]).memo_owner==original[i].memo_owner,"Overwrite Undo restores memos");
    auto clear=memo_request(s,ids,"   \t",true);
    s.edit_transactions("clear",clear,context);
    check(edit_row(s,ids[0]).memo.empty() && edit_row(s,ids[0]).memo_owner==FieldOwnership::manual,"A blank replacement clears an existing memo");
    check(edit_row(s,ids[2]).memo.empty() && edit_row(s,ids[2]).memo_owner==FieldOwnership::manual,"Clear applies to every existing memo");
    check(edit_row(s,ids[1]).memo.empty() && edit_row(s,ids[1]).memo_owner==original[1].memo_owner,"Clearing leaves an already blank memo untouched");
    check(edit_row(s,ids[3]).memo=="   " && edit_row(s,ids[3]).memo_owner==original[3].memo_owner,"Clearing leaves whitespace-only text untouched");
    s.undo_transaction_edit("undo-clear","clear");
    auto same=memo_request(s,{ids[0]},"Bank note",true);
    s.edit_transactions("same-text",same,context);
    check(edit_row(s,ids[0]).memo=="Bank note" && edit_row(s,ids[0]).memo_owner==FieldOwnership::manual,"Retyping the same memo makes it manual");
    s.undo_transaction_edit("undo-same","same-text");
    auto invalid=memo_request(s,{ids[0],{"~transfer-no-source",0}},"No",true);
    refused=false;try{s.edit_transactions("invalid",invalid,context);}catch(...){refused=true;}
    check(refused && !s.review_outcome("invalid") && edit_row(s,ids[0]).memo=="Bank note","An invalid member rejects the whole memo selection");
    auto stale=memo_request(s,ids,"Stale",true);s.ingest("another",source("Another","5"),qif::DateOrder::dmy);
    refused=false;try{s.edit_transactions("stale",stale,context);}catch(...){refused=true;}
    check(refused && !s.review_outcome("stale") && edit_row(s,ids[1]).memo.empty(),"A stale selection rejects every memo change");
    auto with_payee=memo_request(s,{ids[1]},"Nope",true);with_payee.payee="Payee";
    refused=false;try{s.edit_transactions("payee",with_payee,context);}catch(...){refused=true;}
    check(refused && edit_row(s,ids[1]).payee=="Blank","Set memo does not accept a payee");
    auto rename=selection_request(s,LedgerSelectionAction::rename_payee,{ids[1]},"Blank");rename.memo="Hidden";
    refused=false;try{s.edit_transactions("rename-memo",rename,context);}catch(...){refused=true;}
    check(refused && edit_row(s,ids[1]).memo.empty(),"Rename does not accept a memo");
    auto huge=memo_request(s,{ids[1]},std::string(65537,'m'),true);
    refused=false;try{s.edit_transactions("huge",huge,context);}catch(...){refused=true;}
    check(refused && edit_row(s,ids[1]).memo.empty(),"An oversized memo is rejected");
    auto cancelled=memo_request(s,{ids[1],ids[3]},"Cancelled",false);
    OperationContext cancel;int writes=0;cancel.progress=[&](auto phase){if(phase=="Updating selected transactions" && ++writes==2)cancel.request();};
    refused=false;try{s.edit_transactions("cancel",cancelled,cancel);}catch(const OperationCancelled&){refused=true;}
    check(refused && writes==2 && !s.review_outcome("cancel") && edit_row(s,ids[1]).memo.empty() && edit_row(s,ids[3]).memo=="   ","Cancellation rolls back every memo in the selection");
    const auto single=memo_request(s,{ids[3]},"Single change",true);
    for(const auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}){
        const auto before=s.review_sheet().generation;
        bool interrupted=false;
        s.observer([&](auto at){if(at==phase){interrupted=true;throw std::runtime_error("Synthetic interruption");}});
        OperationContext save;
        try{s.edit_transactions("single",single,save);}catch(const std::exception&){}
        s.observer({});
        const bool durable=phase==storage::ImportPhase::after_commit;
        check(interrupted && s.review_outcome("single").has_value()==durable &&
              edit_row(s,ids[3]).memo==(durable?"Single change":"   ") &&
              (s.review_sheet().generation>before)==durable,"Memo and Review agree across the commit boundary");
    }
    OperationContext retry;
    check(!s.edit_transactions("single",single,retry).ledger_update,"A retry cannot publish an old draft");
    s.undo_transaction_edit("undo-single","single");
    check(edit_row(s,ids[3]).memo=="   ","Undo restores the exact memo after retry");
    s.verify();
    std::cout<<"Selected Set memo, overwrite, clear, Undo, retry and rejection passed\n";
}
void adjacent_day_tests(const std::filesystem::path& dir) {
    const Currency cad("CAD");
    const auto row=[](const char* date,const char* amount,const char* payee){return std::string("D")+date+"\nT"+amount+"\nP"+payee+"\n^\n";};
    const auto same_questions=[](ImportStore& store){std::vector<ReviewQuestion> out;for(const auto& question:store.review_sheet().questions)if(question.kind==ReviewKind::same)out.push_back(question);return out;};
    {
        auto store=ImportStore::create(dir/"cluster","test","Checking",cad,"2026-01-01");store.opening(0,"2026-01-01",Money(0,cad));
        store.ingest("accepted","!Type:Bank\n"+row("12/10/2026","-12.00","Alpha")+row("11/10/2026","-12.00","Beta"),qif::DateOrder::dmy);store.accept_all("accept-cluster");
        store.ingest("later","!Type:Bank\n"+row("11/10/2026","-12.00","Beta later")+row("10/10/2026","-12.00","Alpha later"),qif::DateOrder::dmy);
        const auto questions=same_questions(store);check(questions.size()==1 && questions[0].rows.size()==4,"Shifted row joins the neighboring same-day pair and its far partner");
        check(questions[0].reason.find("Dates differ")!=std::string::npos,"The widened question says the dates differ");
        ReviewAnswer merge;merge.generation=store.review_sheet().generation;merge.question=questions[0].key;merge.action=ReviewAction::merge;
        for(const auto& entry:questions[0].rows)if(entry.draft.date=="2026-10-11"){merge.selected.push_back(entry.identity);if(entry.committed)merge.survivor=entry.identity;}
        check(merge.selected.size()==2 && merge.survivor,"The same-day pair can be merged on its own");
        store.answer_review("merge-bridge",merge);
        const auto remainder=same_questions(store);check(remainder.size()==1 && remainder[0].rows.size()==2,"The two-day pair stays one question");
        std::set<std::string> dates;for(const auto& entry:remainder[0].rows)dates.insert(entry.draft.date);
        check(dates.count("2026-10-12")==1 && dates.count("2026-10-10")==1,"The leftover rows are the outer pair");
        check(store.balance().units()==-3600,"Merging the bridge removes one posting");store.verify();
    }
    {
        auto store=ImportStore::create(dir/"sealed","test","Checking",cad,"2026-01-01");store.opening(0,"2026-01-01",Money(0,cad));
        store.ingest("accepted","!Type:Bank\n"+row("12/10/2026","-8.00","Cafe")+row("11/10/2026","-8.00","Cafe"),qif::DateOrder::dmy);store.accept_all("accept-sealed");
        store.ingest("later","!Type:Bank\n"+row("12/10/2026","-8.00","Cafe later")+row("11/10/2026","-8.00","Cafe later"),qif::DateOrder::dmy);
        const auto questions=same_questions(store);check(questions.size()==2 && questions[0].rows.size()==2 && questions[1].rows.size()==2,"Same-day pairs stay separate");
        for(const auto& question:questions)check(question.rows[0].draft.date==question.rows[1].draft.date,"A sealed pair shares a date");store.verify();
    }
    {
        auto store=ImportStore::create(dir/"gap","test","Checking",cad,"2026-01-01");store.opening(0,"2026-01-01",Money(0,cad));
        store.ingest("accepted","!Type:Bank\n"+row("12/10/2026","-4.00","Gap"),qif::DateOrder::dmy);store.accept_all("accept-gap");
        store.ingest("later","!Type:Bank\n"+row("10/10/2026","-4.00","Gap later"),qif::DateOrder::dmy);
        check(same_questions(store).empty(),"Two days apart is not a question without a bridge");store.verify();
    }
    {
        auto store=ImportStore::create(dir/"newer","test","Checking",cad,"2026-01-01");store.opening(0,"2026-01-01",Money(0,cad));
        store.ingest("accepted","!Type:Bank\n"+row("11/10/2026","-6.00","Frontier"),qif::DateOrder::dmy);store.accept_all("accept-newer");
        store.ingest("later","!Type:Bank\n"+row("12/10/2026","-6.00","Frontier later"),qif::DateOrder::dmy);
        check(same_questions(store).empty(),"A row newer than every accepted row is not widened");
        check(store.row({"later",0}).decision.disposition==imports::Disposition::include,"The newer row is not held for duplicate review");store.verify();
    }
    {
        auto store=ImportStore::create(dir/"chain","test","Checking",cad,"2026-01-01");store.opening(0,"2026-01-01",Money(0,cad));
        std::string accepted="!Type:Bank\n";for(const auto* date:{"08/10/2026","09/10/2026","10/10/2026","11/10/2026","12/10/2026"})accepted+=row(date,"-5.00","Daily");
        store.ingest("accepted",accepted,qif::DateOrder::dmy);store.accept_all("accept-chain");
        store.ingest("later","!Type:Bank\n"+row("07/10/2026","-5.00","Daily later"),qif::DateOrder::dmy);
        const auto questions=same_questions(store);check(questions.size()==1 && questions[0].rows.size()==2,"One hop does not swallow consecutive days");store.verify();
    }
    {
        auto store=ImportStore::create(dir/"pair","test","Checking",cad,"2026-01-01");store.opening(0,"2026-01-01",Money(0,cad));
        store.ingest("accepted","!Type:Bank\n"+row("12/10/2026","-3.00","Anchor"),qif::DateOrder::dmy);store.accept_all("accept-pair");
        store.ingest("later","!Type:Bank\n"+row("09/10/2026","-3.00","Left")+row("08/10/2026","-3.00","Right"),qif::DateOrder::dmy);
        const auto questions=same_questions(store);check(questions.size()==1 && questions[0].rows.size()==2,"Two new rows one day apart form one question");store.verify();
    }
    {
        auto store=ImportStore::create(dir/"automatic","test","Checking",cad,"2026-01-01");store.opening(0,"2026-01-01",Money(0,cad));
        store.ingest("accepted","!Type:Bank\n"+row("12/10/2026","-2.00","Same"),qif::DateOrder::dmy);store.accept_all("accept-automatic");
        store.ingest("later","!Type:Bank\n"+row("12/10/2026","-2.00","Same"),qif::DateOrder::dmy);
        check(same_questions(store).empty() && store.current_ledger().size()==1,"A unique same-day payee match is still recognized automatically");store.verify();
    }
    std::cout<<"Adjacent-day duplicate review passed\n";
}
ReviewAnswer follow_link_fixture(ImportStore& s,int outgoing=2,int incoming=2,int splits=0) {
    const Currency cad("CAD");s.opening(0,"2026-01-01",Money(0,cad));s.create_account(2,"Savings",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));
    std::string in="!Type:Bank\n";for(int n=0;n<incoming;++n)in+="D01/01/2026\nT10.00\nPIncoming "+std::to_string(n)+"\n^\n";
    in+="D01/01/2026\nT20.00\nPUnrelated\n^\n";s.ingest("in",in,qif::DateOrder::dmy);s.select_account(1);
    std::string out="!Type:Bank\n";for(int n=0;n<outgoing;++n)out+=std::string("D01/01/2026\nT")+(splits==2 && n==0?"-20.00":splits?"-11.50":"-10.00")+"\nPOutgoing "+std::to_string(n)+(splits==2 && n==0?"\nSUncategorized\n$-10.00\nSUncategorized\n$-10.00":splits?"\nSUncategorized\n$-10.00\nSOther\nEKeep\n$-1.50":"")+"\n^\n";
    out+="D01/01/2026\nT-20.00\nPUnrelated\n^\n";s.ingest("out",out,qif::DateOrder::dmy);
    const auto sheet=s.review_sheet();const auto q=std::find_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& q){return q.kind==ReviewKind::link && q.rows.front().identity==imports::Occurrence{"out",0};});check(q!=sheet.questions.end(),"Repeated transfer group exists");
    ReviewAnswer answer;answer.action=ReviewAction::link;answer.question=q->key;answer.generation=sheet.generation;answer.selected={{"out",0},{"in",0}};if(splits)answer.left_allocation="source-0";return answer;
}
void follow_link_tests(const std::filesystem::path& dir) {
    const Currency cad("CAD");
    for(int mode=0;mode<6;++mode){
        auto s=ImportStore::create(dir/("follow-"+std::to_string(mode)),"test","Checking",cad,"2026-01-01");
        const auto answer=follow_link_fixture(s,mode==1?3:2,mode==1 || mode==2?3:2,mode==5?2:mode==4?1:0);
        const auto before=s.balance();const auto head=s.action_head()->id;
        if(mode==3){s.answer_review("manual-only",answer);check(s.pending_review_links().empty(),"Manual-only link has no automatic result mark");check(s.transfers().size()==1,"Auto Link off leaves remaining pair");s.verify();continue;}
        OperationContext cancelled;cancelled.progress=[&](auto phase){if(phase=="Linking transfers, 2 of 2")cancelled.request();};
        if(mode==0){bool stopped=false;try{s.link_review_group("cancel-follow",answer,cancelled);}catch(const OperationCancelled&){stopped=true;}check(stopped && !s.review_outcome("cancel-follow") && s.transfers().empty() && s.action_head()->id==head,"Cancellation rolls back manual and automatic links");s.verify();}
        OperationContext context;const auto result=s.link_review_group("follow",answer,context);const auto count=mode==1 || mode==2 || mode==5?1u:2u;
        check(result.linked_pairs==count && s.review_outcome("follow")->linked_pairs==count && s.transfers().size()==count,"Only newly unambiguous pairs in the original component link");
        check(s.balance()==before && s.action_head()->id=="follow","Group keeps balance and one Undo head");
        OperationContext retry;s.link_review_group("follow",answer,retry);check(s.transfers().size()==count,"Exact retry does not relink");
        auto changed=answer;changed.selected[1]={"in",1};bool refused=false;try{OperationContext c;s.link_review_group("follow",changed,c);}catch(const std::exception&){refused=true;}check(refused,"Changed retry refused");
        const auto linked_endpoints=[&]{
            std::vector<std::pair<transfers::Endpoint,transfers::Endpoint>> endpoints;
            for(const auto& transfer:s.transfers())
                if(transfer.link.origin.state!=transfers::State::removed && transfer.link.destination.state!=transfers::State::removed)
                    endpoints.emplace_back(transfer.link.origin.endpoint,transfer.link.destination.endpoint);
            return endpoints;
        };
        const auto original_links=linked_endpoints();
        const auto original_mark_count=s.pending_review_links().size();
        s.verify();
        s.undo_action("undo-follow",s.preview_undo("follow",s.action_token()));check(s.action_head()->id==head && s.balance()==before,"One Undo restores the previous head and balance");
        for(const auto& t:s.transfers())check(t.link.origin.state==transfers::State::removed || t.link.destination.state==transfers::State::removed,"One Undo removes every link");s.verify();
        UndoPreview redo;redo.token=s.action_token();redo.action=s.redo_history().front();
        if(mode==0){
            auto automatic=answer;automatic.automatic=true;automatic.generation=s.review_sheet().generation;
            OperationContext staged;
            bool rejected=false;
            try{s.merge_review_batch("staged-automatic",{automatic},staged);}catch(const storage::ImportError&){rejected=true;}
            check(rejected && !s.review_outcome("staged-automatic"),"A staged batch cannot submit automatic links");
            bool interrupted=false;
            s.observer([&](auto phase){
                if(phase==storage::ImportPhase::before_commit){interrupted=true;throw std::runtime_error("Synthetic pre-commit failure");}
            });
            bool failed=false;try{s.redo_action("redo-follow",redo);}catch(const std::runtime_error&){failed=true;}
            s.observer({});
            check(interrupted && failed && linked_endpoints().empty() && s.action_token()==redo.token &&
                  !s.redo_action_outcome("redo-follow",redo) && s.redo_history().size()==1,
                  "A failed Redo rolls back both links and retains the recipe");
            s.verify();
            interrupted=false;
            s.observer([&](auto phase){
                if(phase==storage::ImportPhase::after_commit){interrupted=true;throw std::runtime_error("Synthetic lost acknowledgement");}
            });
            failed=false;try{s.redo_action("redo-follow",redo);}catch(const std::runtime_error&){failed=true;}
            s.observer({});
            check(interrupted && failed && s.redo_action_outcome("redo-follow",redo) && s.redo_history().empty(),
                  "A lost acknowledgement retains both saved links and consumes Redo");
        }
        s.redo_action("redo-follow",redo);s.verify();
        const auto outcome=s.review_outcome("redo-follow");
        check(s.action_head()->id=="redo-follow" && outcome && outcome->linked_pairs==count &&
              linked_endpoints()==original_links && s.balance()==before &&
              s.pending_review_links().size()==original_mark_count,
              "Redo restores exactly the saved links, balance, and automatic marks");
        if(count==2){check(s.preview_unmerge({{"out",1}}).available,"Automatic child can be unmerged individually");s.unmerge("break-follow",{{"out",1}});s.verify();s.undo_action("undo-break-follow",s.preview_undo(s.action_head()->id,s.action_token()));s.verify();}
        if(mode==4){s.select_account(1);const auto extra=s.row({"out",1}).draft->transaction.allocations()[1];check(extra.amount.units()==-150 && extra.category=="Other" && extra.memo=="Keep","Follow-on link leaves other splits unchanged");}
    }
    std::cout<<"Manual Link follow-on matching passed\n";
}
void follow_link_faults(const std::filesystem::path& dir) {
    fault_vfs::install();const Currency cad("CAD");const auto base=dir/"follow-base";ReviewAnswer answer;
    {auto s=ImportStore::create(base,"test","Checking",cad,"2026-01-01");answer=follow_link_fixture(s,2,2,true);}
    const auto saved=[](ImportStore& s){return s.review_outcome("follow").has_value();};
    const auto apply=[&](ImportStore& s){OperationContext context;s.link_review_group("follow",answer,context);};
    const auto verify=[&](ImportStore& s){s.verify();const auto done=saved(s);check(s.transfers().size()==(done?2u:0u),"Manual and follow-on links are atomic");s.select_account(1);check(s.balance().units()==-4300,"Split totals survive link faults");const auto extra=s.row({"out",1}).draft->transaction.allocations()[1];check(extra.amount.units()==-150 && extra.memo=="Keep","Other split survives faults");check((s.action_head()->id=="follow")==done,"Undo publication is atomic with links");};
    const int positions = fault_vfs::sweep(2000, [&](int nth) {const auto trial=dir/"follow-trial";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);bool fired;
        {auto s=ImportStore::open(trial,"test");fault_vfs::arm(nth,nth%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{apply(s);}catch(...){if(!fault_vfs::fired)throw;}fired=fault_vfs::fired;fault_vfs::disarm();}
        {auto s=ImportStore::open(trial,"test");verify(s);apply(s);check(saved(s),"Follow-on retry saves once");apply(s);verify(s);s.undo_action("undo",s.preview_undo("follow",s.action_token()));s.verify();}
        return fired;
    });
    check(positions>0 && positions<1999,"Follow-on fault sweep completed");
    for(const auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}){
        const auto trial=dir/"follow-crash";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);
        const auto child=fork();check(child>=0,"fork");if(child==0){try{auto s=ImportStore::open(trial,"test");s.observer([&](auto at){if(at==phase)_exit(71);});apply(s);_exit(72);}catch(...){_exit(73);}}
        int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71,"Follow-on commit interrupted");
        auto s=ImportStore::open(trial,"test");check(saved(s)==(phase==storage::ImportPhase::after_commit),"Follow-on durable outcome");verify(s);apply(s);s.undo_action("undo",s.preview_undo("follow",s.action_token()));s.verify();
    }
    std::cout<<"Follow-on Link fault positions: "<<positions<<"\n";
}

void automatic_review_faults(const std::filesystem::path& dir) {
    fault_vfs::install();const Currency cad("CAD");
    for(int mode=0;mode<4;++mode){
        const auto base=dir/("auto-base-"+std::to_string(mode));ReviewAnswer request;
        {auto s=ImportStore::create(base,"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));
        s.ingest("old",mode==1?"!Type:Bank\nD01/01/2026\nT-11.50\nPOld\nSUncategorized\n$-10.00\nSOther\nEKeep this memo\n$-1.50\n^\n":source("Old"),qif::DateOrder::dmy);s.accept_all("accept-old");
        if(mode==1){s.create_account(2,"Visa",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));}
        s.ingest("new",source("New",mode==1?"10.00":"-10.00"),qif::DateOrder::dmy);
        const auto plan=s.automatic_review_plan({"new"},mode!=1,mode==1);check(plan.size()==1,"Fault fixture eligible");request=plan[0];
        if(mode>=2)s.answer_automatic_review("merge",request);}
        const auto apply=[&](ImportStore& s){if(mode==2)s.accept_all("operation");else if(mode==3)s.unmerge("operation",{{"old",0}});else if(mode==1){if(!s.review_outcome("operation-1")){OperationContext context;s.save_automatic_import_review("operation",{request},context);}}else s.answer_automatic_review("operation",request);};
        const auto saved=[&](ImportStore& s){return mode==2?s.acceptance_outcome("operation").has_value():s.review_outcome(mode==1?"operation-1":"operation").has_value();};
        const auto verify=[&](ImportStore& s){s.select_account(1);const bool done=saved(s);s.verify();
            if(mode==0)check(s.balance().units()==(done?-1000:-2000) && s.merge_survivors().size()==(done?1:0),"Merge money and mark atomic");
            if(mode==1){const auto extra=s.row({"old",0}).draft->transaction.allocations().at(1);check(extra.amount.units()==-150 && extra.category=="Other" && extra.memo=="Keep this memo","Unrelated split preserved across bulk faults");check(s.balance().units()==-1150 && s.pending_review_links().size()==(done?1:0),"Link money and mark atomic");s.select_account(2);check(s.balance().units()==1000,"Other account preserved");}
            if(mode==2)check(s.balance().units()==-1000 && s.merge_survivors().size()==(done?0:1),"Mark acceptance atomic");
            if(mode==3)check(s.balance().units()==(done?-2000:-1000) && s.merge_survivors().size()==(done?0:1),"Accepted-survivor Unmerge atomic");
        };
        const int positions = fault_vfs::sweep(2000, [&](int nth) {const auto trial=dir/"auto-trial";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);bool fired;
            {auto s=ImportStore::open(trial,"test");fault_vfs::arm(nth,nth%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{apply(s);}catch(...){if(!fault_vfs::fired)throw;}fired=fault_vfs::fired;fault_vfs::disarm();}
            {auto s=ImportStore::open(trial,"test");verify(s);apply(s);check(saved(s),"Retry saved once");apply(s);verify(s);}
            return fired;
        });
        check(positions>0 && positions<1999,"Fault sweep completed");
        for(const auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}){
            const auto trial=dir/"auto-crash";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);
            const auto child=fork();check(child>=0,"fork");if(child==0){try{auto s=ImportStore::open(trial,"test");s.observer([&](auto at){if(at==phase)_exit(71);});apply(s);_exit(72);}catch(...){_exit(73);}}
            int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71,"Automatic boundary interrupted");
            auto s=ImportStore::open(trial,"test");check(saved(s)==(phase==storage::ImportPhase::after_commit),"Automatic durable outcome");verify(s);apply(s);verify(s);
        }
        std::cout<<"Automatic fault mode "<<mode<<": "<<positions<<" positions\n"<<std::flush;
    }
    const auto base=dir/"bulk-date-base";std::vector<ReviewAnswer> plan;
    {auto s=ImportStore::create(base,"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));
    s.ingest("old","!Type:Bank\nD02/01/2026\nT-10.00\nPOld\n^\nD04/01/2026\nT-20.00\nPOlder\n^\n",qif::DateOrder::dmy);s.accept_all("accept");
    s.ingest("new","!Type:Bank\nD02/01/2026\nT-10.00\nPNew\n^\nD03/01/2026\nT-20.00\nPNewer\n^\n",qif::DateOrder::dmy);
    plan=s.automatic_review_plan({"new"},true,false);check(plan.size()==2,"Bulk fault fixture includes both date passes");}
    const auto saved=[](ImportStore& s){return s.review_outcome("bulk-1").has_value();};
    const auto apply=[&](ImportStore& s){OperationContext context;s.save_automatic_import_review("bulk",plan,context);};
    const auto verify=[&](ImportStore& s){const bool done=saved(s);check(s.review_outcome("bulk-2").has_value()==done && s.balance().units()==(done?-3000:-6000) && s.merge_survivors().size()==(done?2u:0u),"Both date passes are atomic");s.verify();};
    const int positions = fault_vfs::sweep(2000, [&](int nth) {
        const auto trial=dir/"bulk-trial";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);bool fired;
        {auto s=ImportStore::open(trial,"test");fault_vfs::arm(nth,nth%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{apply(s);}catch(...){if(!fault_vfs::fired)throw;}fired=fault_vfs::fired;fault_vfs::disarm();}
        {auto s=ImportStore::open(trial,"test");verify(s);if(!saved(s))apply(s);check(saved(s),"Failed bulk date save retries successfully");verify(s);}
        return fired;
    });
    check(positions>0 && positions<1999,"Bulk date fault sweep completed");
    for(const auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}){
        const auto trial=dir/"bulk-crash";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);
        const auto child=fork();check(child>=0,"fork");if(child==0){try{auto s=ImportStore::open(trial,"test");s.observer([&](auto at){if(at==phase)_exit(71);});apply(s);_exit(72);}catch(...){_exit(73);}}
        int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71,"Bulk date save boundary interrupted");
        auto s=ImportStore::open(trial,"test");check(saved(s)==(phase==storage::ImportPhase::after_commit),"Bulk date save durable outcome");verify(s);if(!saved(s))apply(s);verify(s);
    }
    std::cout<<"Bulk date fault positions: "<<positions<<"\n";

}
void automatic_review_tests(const std::filesystem::path& dir) {
    const Currency cad("CAD");
    const auto path=dir/"automatic";
    auto store=ImportStore::create(path,"test","Checking",cad,"2026-01-01");store.opening(0,"2026-01-01",Money(0,cad));
    store.ingest("old",source("Old payee"),qif::DateOrder::dmy);store.accept_all("accept-old");
    store.ingest("new",source("New payee"),qif::DateOrder::dmy);
    check(store.automatic_review_plan({"new"},false,false).empty(),"Both options off");
    check(store.automatic_review_plan({"unrelated"},true,true).empty(),"Only current import participates");
    auto plan=store.automatic_review_plan({"new"},true,false);check(plan.size()==1 && plan[0].survivor==imports::Occurrence{"old",0},"Accepted survivor chosen");
    store.answer_automatic_review("auto-merge",plan[0]);store.answer_automatic_review("auto-merge",plan[0]);
    check(store.balance().units()==-1000 && store.transaction_accepted({"old",0}) && !store.transaction_accepted({"new",0}),"Merge does not accept transactions");
    check(store.merge_survivors()==std::vector<imports::Occurrence>{{"old",0}},"Accepted survivor marked");
    check(store.preview_unmerge({{"old",0}}).available,"Accepted survivor can be unmerged");
    store.undo_action("undo-auto-merge",store.preview_undo("auto-merge",store.action_token()));
    check(store.merge_survivors().empty() && store.balance().units()==-2000,"Undo automatic merge");
    UndoPreview merge_redo;merge_redo.token=store.action_token();merge_redo.action=store.redo_history().front();store.redo_action("redo-auto-merge",merge_redo);
    check(store.merge_survivors().size()==1 && store.balance().units()==-1000,"Redo retains automatic result mark");
    test_session::close_reopen(store,path,"test");
    check(store.merge_survivors().size()==1 && store.preview_unmerge({{"old",0}}).available,"Mark and Unmerge survive close");
    store.accept_all("accept-marks");check(store.merge_survivors().empty(),"Accept clears marks even without new postings");
    const auto undo=store.preview_undo("accept-marks",store.action_token());store.undo_action("undo-accept-marks",undo);
    check(store.merge_survivors().size()==1,"Undo Accept restores marks");
    UndoPreview redo;redo.token=store.action_token();redo.action=store.redo_history().front();store.redo_action("redo-accept-marks",redo);
    check(store.merge_survivors().empty(),"Redo Accept clears marks");
    test_session::close_reopen(store,path,"test");check(store.merge_survivors().empty(),"Cleared marks stay cleared after close");
    store.unmerge("split-auto",{{"old",0}});check(store.balance().units()==-2000 && store.merge_survivors().empty(),"Unmerge restores new row beside accepted survivor");store.verify();
    // Multiple candidates stay manual; resolving some cannot expand a saved plan.
    store.ingest("third",source("Third payee"),qif::DateOrder::dmy);
    check(store.automatic_review_plan({"third"},true,true).empty(),"Three-row group stays manual");
    auto adjacent=ImportStore::create(dir/"auto-adjacent","test","Checking",cad,"2026-01-01");adjacent.opening(0,"2026-01-01",Money(0,cad));
    adjacent.ingest("old","!Type:Bank\nD02/01/2026\nT-10.00\nPOld\n^\n",qif::DateOrder::dmy);adjacent.accept_all("accept");adjacent.ingest("new",source("New"),qif::DateOrder::dmy);
    plan=adjacent.automatic_review_plan({"new"},true,true);check(plan.size()==1,"Adjacent-day unique pair is automatic");
    {OperationContext context;adjacent.save_automatic_import_review("adjacent-save",plan,context);}
    check(adjacent.balance().units()==-1000 && adjacent.preview_unmerge({{"old",0}}).available,"Adjacent merge keeps exact balance and Unmerge");
    check(adjacent.action_head() && adjacent.action_head()->kind==ActionKind::import,"Adjacent matching preserves the import Undo step");
    adjacent.undo_import("undo-adjacent","new",adjacent.ledger_edit_generation());
    check(adjacent.merge_survivors().empty() && adjacent.balance().units()==-1000,"Import Undo removes adjacent-day merge");adjacent.verify();
    // One snapshot contains competing dates. Same-day endpoints are reserved
    // before the second pass; reverse ambiguity is still counted.
    const auto dated=[](const char* date,const char* amount,const char* payee){return std::string("D")+date+"\nT"+amount+"\nP"+payee+"\n^\n";};
    for(int mode=0;mode<4;++mode){
        auto s=ImportStore::create(dir/("date-priority-"+std::to_string(mode)),"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));
        s.create_account(2,"Visa",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));
        std::string incoming="!Type:Bank\n"+dated("02/01/2026","10.00","First");
        if(mode<2)incoming+=dated("04/01/2026","10.00","Second");
        s.ingest("in",incoming,qif::DateOrder::dmy);s.accept_all("accept-in");s.select_account(1);
        std::string outgoing="!Type:Bank\n";
        if(mode==0)outgoing+=dated("02/01/2026","-10.00","Exact")+dated("03/01/2026","-10.00","Adjacent");
        if(mode==1)outgoing+=dated("03/01/2026","-10.00","Ambiguous");
        if(mode==2)outgoing+=dated("09/01/2026","-10.00","Seven days");
        if(mode==3)outgoing+=dated("10/01/2026","-10.00","Eight days");
        s.ingest("out",outgoing,qif::DateOrder::dmy);
        auto planned=s.automatic_review_plan({"out"},false,true);
        check(planned.size()==(mode==0?2u:mode==2?1u:0u),"Same-day priority, adjacent ambiguity and seven-day boundary");
        if(!planned.empty()){
            if(mode==0){
                check(planned[0].selected[0]==imports::Occurrence{"out",0} && planned[0].selected[1]==imports::Occurrence{"in",0},"Exact pair is planned first");
                OperationContext cancelled;int count=0;cancelled.progress=[&](auto){if(++count==2)cancelled.request();};
                bool stopped=false;try{s.save_automatic_import_review("cancel-dates",planned,cancelled);}catch(const OperationCancelled&){stopped=true;}
                check(stopped && s.pending_review_links().empty(),"Cancellation rolls back both date passes");s.verify();
            }
            OperationContext context;s.save_automatic_import_review("save-dates",planned,context);
            check(s.pending_review_links().size()==planned.size(),"Both passes bulk-save links");
        }
        s.verify();
    }
    {
        auto s=ImportStore::create(dir/"duplicate-date-priority","test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));
        s.ingest("old","!Type:Bank\n"+dated("04/01/2026","-10.00","First")+dated("02/01/2026","-10.00","Second"),qif::DateOrder::dmy);s.accept_all("accept");
        s.ingest("new","!Type:Bank\n"+dated("02/01/2026","-10.00","Exact")+dated("03/01/2026","-10.00","Adjacent"),qif::DateOrder::dmy);
        auto planned=s.automatic_review_plan({"new"},true,false);
        check(planned.size()==2,"Duplicate same-day pair frees one adjacent-day pair");
        OperationContext context;s.save_automatic_import_review("save-dates",planned,context);
        check(s.balance().units()==-2000 && s.merge_survivors().size()==2,"Duplicate date passes save exact totals");s.verify();
    }
    for(int mode=0;mode<2;++mode){
        auto s=ImportStore::create(dir/("adjacent-ambiguous-"+std::to_string(mode)),"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));
        s.ingest("old","!Type:Bank\n"+dated("02/01/2026","-10.00","First")+(mode==0?dated("02/01/2026","-10.00","Second"):""),qif::DateOrder::dmy);s.accept_all("accept");
        s.ingest("new","!Type:Bank\n"+dated("01/01/2026","-10.00","One")+(mode==1?dated("01/01/2026","-10.00","Two"):""),qif::DateOrder::dmy);
        check(s.automatic_review_plan({"new"},true,true).empty(),"Adjacent duplicate ambiguity in either direction stays manual");s.verify();
    }
    auto links=ImportStore::create(dir/"auto-links","test","Checking",cad,"2026-01-01");links.opening(0,"2026-01-01",Money(0,cad));links.create_account(2,"Visa",cad,"2026-01-01");links.select_account(2);links.opening(0,"2026-01-01",Money(0,cad));links.select_account(1);
    links.ingest("out",source("Payment"),qif::DateOrder::dmy);links.accept_all("accept-out");links.select_account(2);links.ingest("in",source("Receipt","10.00"),qif::DateOrder::dmy);
    plan=links.automatic_review_plan({"in"},false,true);check(plan.size()==1 && plan[0].action==ReviewAction::link,"Mutually unique link chosen");
    links.answer_automatic_review("auto-link",plan[0]);check(links.pending_review_links().size()==1,"Link has pending result mark");check(links.preview_unmerge({{"out",0}}).available,"Automatic link can be unmerged");links.verify();
    links.accept_all("accept-link");check(links.pending_review_links().empty(),"Accept clears link marks");links.verify();
    auto ambiguous=ImportStore::create(dir/"auto-ambiguous","test","Checking",cad,"2026-01-01");ambiguous.opening(0,"2026-01-01",Money(0,cad));ambiguous.create_account(2,"Visa",cad,"2026-01-01");ambiguous.select_account(2);ambiguous.opening(0,"2026-01-01",Money(0,cad));
    ambiguous.ingest("in",source("Receipt","10.00"),qif::DateOrder::dmy);ambiguous.select_account(1);ambiguous.ingest("out",source("One")+source("Two").substr(11),qif::DateOrder::dmy);
    check(ambiguous.automatic_review_plan({"out"},true,true).empty(),"Reverse competitor blocks a two-row card");
    for(int mode=0;mode<2;++mode){
        auto s=ImportStore::create(dir/("auto-skip-"+std::to_string(mode)),"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));
        if(mode==0){s.ingest("same",source("One")+source("Two").substr(11),qif::DateOrder::dmy);check(s.automatic_review_plan({"same"},true,true).empty(),"Survivor ambiguity stays manual");continue;}
        s.create_account(2,"Visa",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));
        s.ingest("in",mode==1?source("Receipt","10.00"):"!Type:Bank\nD01/01/2026\nT11.50\nPReceipt\nSUncategorized\n$10.00\nSOther\n$1.50\n^\n",qif::DateOrder::dmy);
        s.select_account(1);s.ingest("out",mode==1?"!Type:Bank\nD01/01/2026\nT-10.40\nPPayment\nL[Visa]\n^\n":source("Payment"),qif::DateOrder::dmy);
        check(!s.review_sheet().questions.empty() && s.automatic_review_plan({"out"},false,true).empty(),"Difference or split choice stays manual");
    }
    for(int mode=0;mode<6;++mode){
        // Explicit destination covers replacement of a generated counterpart.
        // Repeated exact splits, disqualified categories and both-side splits
        // exercise allocation uniqueness independently of transaction uniqueness.
        auto s=ImportStore::create(dir/("auto-split-"+std::to_string(mode)),"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));
        s.create_account(2,"Savings",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));s.select_account(1);
        std::string outgoing=mode==1
            ?"!Type:Bank\nD01/01/2026\nT-20.00\nPPayment\nSUncategorized\n$-10.00\nSUncategorized\n$-10.00\n^\n"
            :"!Type:Bank\nD01/01/2026\nT-11.50\nPPayment\nS[Savings]\n$-10.00\nSOther\nEKeep this memo\n$-1.50\n^\n";
        if(mode==5){outgoing.replace(outgoing.find("T-11.50"),7,"T-8.50");outgoing.replace(outgoing.find("$-1.50"),6,"$1.50");}
        s.ingest("out",outgoing,qif::DateOrder::dmy);
        const auto before=*s.row({"out",0}).draft;
        s.select_account(2);
        s.ingest("in",mode==2?"!Type:Bank\nD01/01/2026\nT10.00\nPReceipt\nLOther\n^\n":mode==3?"!Type:Bank\nD01/01/2026\nT12.00\nPReceipt\nSUncategorized\n$10.00\nSOther\n$2.00\n^\n":mode==5?"!Type:Bank\nD02/01/2026\nT10.00\nPReceipt\n^\n":source("Receipt","10.00"),qif::DateOrder::dmy);
        const auto incoming=*s.row({"in",0}).draft;
        auto planned=s.automatic_review_plan({"in"},false,true);
        if(mode==1 || mode==2){check(planned.empty(),"Multiple exact allocations or disqualified category stay manual");s.verify();continue;}
        check(planned.size()==1 && !planned[0].left_allocation.empty() && !planned[0].right_allocation.empty(),"Unique split pair carries stable identities");
        auto unchanged=[&]{
            s.select_account(1);const auto draft=*s.row({"out",0}).draft;
            const auto& extra=draft.transaction.allocations().at(1);const auto& original=before.transaction.allocations().at(1);
            check(draft.transaction.effective_total()==before.transaction.effective_total() && draft.transaction.allocations().size()==2 && extra.identity==original.identity && extra.amount==original.amount && extra.category==original.category && extra.memo==original.memo && extra.category_binding==original.category_binding && extra.source_ordinal==original.source_ordinal && extra.category_owner==original.category_owner && extra.memo_owner==original.memo_owner && extra.category_rule==original.category_rule && extra.memo_rule==original.memo_rule,"Other outgoing split stays unchanged");
            s.select_account(2);const auto right=*s.row({"in",0}).draft;
            check(right.transaction.effective_total()==incoming.transaction.effective_total() && right.transaction.allocations().size()==incoming.transaction.allocations().size(),"Incoming total and split count stay unchanged");
            if(mode==3)check(right.transaction.allocations()[1].amount==incoming.transaction.allocations()[1].amount && right.transaction.allocations()[1].category==incoming.transaction.allocations()[1].category,"Other incoming split stays unchanged");
        };
        if(mode==4){auto bad=planned;bad[0].left_allocation="source-1";bool refused=false;try{OperationContext c;s.save_automatic_import_review("bad-split",bad,c);}catch(const std::exception&){refused=true;}check(refused && s.pending_review_links().empty(),"Wrong split identity is refused atomically");unchanged();}
        if(mode==0){OperationContext cancelled;cancelled.progress=[&](auto phase){if(phase=="Saving the import matches")cancelled.request();};bool stopped=false;try{s.save_automatic_import_review("cancel-split",planned,cancelled);}catch(const OperationCancelled&){stopped=true;}check(stopped && s.pending_review_links().empty(),"Cancellation rolls back the split link");unchanged();s.verify();}
        OperationContext context;s.save_automatic_import_review("save-split",planned,context);unchanged();
        check(s.pending_review_links().size()==1 && s.action_head() && s.action_head()->kind==ActionKind::import,"Split link shares import Undo");
        check(s.preview_unmerge({{"out",0}}).available,"Split link can be unmerged");s.verify();
        s.unmerge("break-split",{{"out",0}});unchanged();s.verify();
        s.undo_action("undo-break-split",s.preview_undo(s.action_head()->id,s.action_token()));unchanged();s.verify();
        s.undo_import("undo-split-import","in",s.ledger_edit_generation());s.select_account(1);
        check(s.pending_review_links().empty() && s.row({"out",0}).draft->transaction.effective_total()==before.transaction.effective_total(),"Import Undo removes split link and preserves outgoing total");s.verify();
    }
    {
        const auto manual_path=dir/"manual-marks";
        auto s=ImportStore::create(manual_path,"test","Checking",cad,"2026-01-01");
        s.opening(0,"2026-01-01",Money(0,cad));
        s.ingest("old",source("Old"),qif::DateOrder::dmy);
        s.accept_all("accept-old");
        s.ingest("new",source("New"),qif::DateOrder::dmy);
        const imports::Occurrence kept{"old",0},hidden{"new",0};
        const std::vector<imports::Occurrence> marked{kept};
        answer(s,"manual-merge",ReviewAction::merge,{kept,hidden},kept);
        check(s.merge_survivors()==marked,"Manual merge marks an accepted survivor");
        check(s.balance().units()==-1000 && s.transaction_accepted(kept) && !s.transaction_accepted(hidden),"Manual merge preserves acceptance and counts the payment once");
        s.undo_action("undo-manual-merge",s.preview_undo("manual-merge",s.action_token()));
        check(s.merge_survivors().empty() && s.balance().units()==-2000,"Undo manual merge removes its mark");
        UndoPreview manual_redo;
        manual_redo.token=s.action_token();
        manual_redo.action=s.redo_history().front();
        s.redo_action("redo-manual-merge",manual_redo);
        test_session::close_reopen(s,manual_path,"test");
        check(s.merge_survivors()==marked && s.balance().units()==-1000,"Manual merge mark survives Redo and close");
        s.accept_all("accept-manual-mark");
        check(s.merge_survivors().empty(),"Accept clears the manual merge mark without new postings");
        s.undo_action("undo-accept-manual-mark",s.preview_undo("accept-manual-mark",s.action_token()));
        check(s.merge_survivors()==marked,"Undo Accept restores the manual merge mark");
        s.unmerge("unmerge-manual",marked);
        check(s.merge_survivors().empty() && s.balance().units()==-2000,"Unmerge removes the manual mark and restores the hidden posting");
        check(s.transaction_accepted(kept) && !s.transaction_accepted(hidden),"Unmerge preserves the two acceptance states");
        s.verify();
    }
    {const auto retained=dir/"retained-accept";auto s=ImportStore::create(retained,"test","Checking",cad,"2026-01-01");s.opening(0,"2026-01-01",Money(0,cad));
    s.ingest("old",source("Old"),qif::DateOrder::dmy);s.accept_all("accept-old");s.ingest("new",source("New"),qif::DateOrder::dmy);
    s.answer_automatic_review("automatic",s.automatic_review_plan({"new"},true,false).front());s.accept_all("accept-result");
    s.ingest("later",source("Unrelated","-3.00"),qif::DateOrder::dmy);test_session::close_reopen(s,retained,"test");
    check(s.merge_survivors().empty() && s.balance().units()==-1300,"Full close pruning keeps the acceptance boundary");s.verify();}
    {auto pairs=ImportStore::create(dir/"auto-pairs","test","Checking",cad,"2026-01-01");pairs.opening(0,"2026-01-01",Money(0,cad));
    const auto file=[](const char* one,const char* two){return std::string("!Type:Bank\nD01/01/2026\nT-10.00\nP")+one+"\n^\nD02/01/2026\nT-25.00\nP"+two+"\n^\n";};
    pairs.ingest("old",file("Old one","Old two"),qif::DateOrder::dmy);pairs.accept_all("accept-old");pairs.ingest("new",file("New one","New two"),qif::DateOrder::dmy);
    auto plan=pairs.automatic_review_plan({"new"},true,false);check(plan.size()==2,"Two disjoint duplicate pairs");
    auto bad=plan[0];bad.survivor=*bad.survivor==bad.selected[0]?bad.selected[1]:bad.selected[0];
    bool refused=false;try{pairs.answer_automatic_review("bad-survivor",bad);}catch(const std::exception&){refused=true;}
    check(refused && !pairs.review_outcome("bad-survivor"),"Wrong survivor is not saved");
    pairs.answer_automatic_review("pair-1",plan[0]);
    auto second=plan[1];second.generation=pairs.ledger_edit_generation();pairs.answer_automatic_review("pair-2",second);
    check(pairs.balance().units()==-3500 && pairs.merge_survivors().size()==2,"Both automatic pairs saved separately");
    auto again=plan[0];again.generation=pairs.ledger_edit_generation();
    refused=false;try{pairs.answer_automatic_review("again",again);}catch(const std::exception&){refused=true;}
    check(refused && !pairs.review_outcome("again"),"A pair that is no longer one-to-one is left");
    pairs.undo_action("undo-pair-2",pairs.preview_undo("pair-2",pairs.action_token()));
    const auto undone=pairs.balance().units();check(pairs.merge_survivors().size()==1 && (undone==-4500 || undone==-6000),"Undo removes one automatic pair");pairs.verify();}
    {auto batch=ImportStore::create(dir/"auto-import","test","Checking",cad,"2026-01-01");batch.opening(0,"2026-01-01",Money(0,cad));
    const auto file=[](const char* one,const char* two){return std::string("!Type:Bank\nD01/01/2026\nT-10.00\nP")+one+"\n^\nD02/01/2026\nT-25.00\nP"+two+"\n^\n";};
    batch.ingest("old",file("Old one","Old two"),qif::DateOrder::dmy);batch.accept_all("accept-old");batch.ingest("new",file("New one","New two"),qif::DateOrder::dmy);
    auto plan=batch.automatic_review_plan({"new"},true,false);check(plan.size()==2,"Import plan has two pairs");
    OperationContext context;batch.save_automatic_import_review("auto-import",plan,context);
    const auto head=batch.action_head();check(head && head->kind==ActionKind::import && head->payload=="new","Automatic pairs stay inside the import Undo step");
    check(batch.merge_survivors().size()==2 && batch.balance().units()==-3500,"Both pairs are saved with the import");
    check(batch.preview_unmerge({*plan[0].survivor}).available,"One automatic merge can be broken");
    batch.unmerge("break-one",{*plan[0].survivor});check(batch.merge_survivors().size()==1,"Unmerge breaks one pair");
    batch.undo_action("undo-break",batch.preview_undo(batch.action_head()->id,batch.action_token()));
    check(batch.merge_survivors().size()==2,"Undo of Unmerge restores that pair");
    batch.undo_import("undo-new","new",batch.ledger_edit_generation());
    check(batch.merge_survivors().empty() && batch.balance().units()==-3500,"Undo import removes the new rows and both merges");batch.verify();}
    {auto joined=ImportStore::create(dir/"auto-import-link","test","Checking",cad,"2026-01-01");joined.opening(0,"2026-01-01",Money(0,cad));joined.create_account(2,"Visa",cad,"2026-01-01");joined.select_account(2);joined.opening(0,"2026-01-01",Money(0,cad));joined.select_account(1);
    joined.ingest("out",source("Payment"),qif::DateOrder::dmy);joined.accept_all("accept-out");joined.select_account(2);joined.ingest("in",source("Receipt","10.00"),qif::DateOrder::dmy);
    auto plan=joined.automatic_review_plan({"in"},false,true);check(plan.size()==1,"Import link plan");
    OperationContext context;joined.save_automatic_import_review("auto-link-import",plan,context);
    const auto head=joined.action_head();check(head && head->kind==ActionKind::import && head->payload=="in","Automatic link stays inside the import Undo step");
    check(joined.pending_review_links().size()==1 && joined.preview_unmerge({{"out",0}}).available,"Automatic link can be broken");
    joined.unmerge("break-link",{{"out",0}});check(joined.pending_review_links().empty(),"Unmerge breaks the link");
    joined.undo_action("undo-break-link",joined.preview_undo(joined.action_head()->id,joined.action_token()));
    check(joined.pending_review_links().size()==1,"Undo of Unmerge restores the link");
    joined.undo_import("undo-in","in",joined.ledger_edit_generation());
    check(joined.pending_review_links().empty(),"Undo import removes the automatic link");joined.verify();}
    std::cout<<"Automatic review passed\n";
}
void cross_account_selection_tests(const std::filesystem::path& dir){
    const Currency cad("CAD"),usd("USD");
    auto s=ImportStore::create(dir/"cross-account","test","Checking",cad,"2026-01-01");
    s.opening(0,"2026-01-01",Money(0,cad));
    s.ingest("checking",source("Cafe","-10.00"),qif::DateOrder::dmy);s.accept_all("accept-checking",false);
    s.create_account(2,"Visa",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));
    s.ingest("visa",source("Shop","-20.00"),qif::DateOrder::dmy);s.accept_all("accept-visa",false);
    s.create_account(3,"Cash",usd,"2026-01-01");s.select_account(3);s.opening(0,"2026-01-01",Money(0,usd));
    s.ingest("cash",source("Taxi","-3.00"),qif::DateOrder::dmy);s.accept_all("accept-cash",false);
    s.select_account(1);
    const std::vector<imports::Occurrence> ids{{"checking",0},{"visa",0},{"cash",0}};
    const auto expect_payees=[&](const char* checking,const char* visa,const char* cash){
        check(s.account().identity==1,"The open account stays Checking");
        s.select_account(1);check(edit_row(s,{"checking",0}).payee==checking,"Checking payee");
        s.select_account(2);check(edit_row(s,{"visa",0}).payee==visa,"Visa payee");
        s.select_account(3);check(edit_row(s,{"cash",0}).payee==cash,"Cash payee");
        s.select_account(1);
    };
    const auto expect_balances=[&]{
        const auto open=s.account().identity;
        s.select_account(1);check(s.balance().units()==-1000,"Checking balance is unchanged");
        s.select_account(2);check(s.balance().units()==-2000,"Visa balance is unchanged");
        s.select_account(3);check(s.balance().units()==-300,"Cash balance is unchanged");
        s.select_account(open);
    };
    OperationContext context;
    auto rename=selection_request(s,LedgerSelectionAction::rename_payee,ids,"Renamed");
    s.edit_transactions("rename",rename,context);s.edit_transactions("rename",rename,context);
    expect_payees("Renamed","Renamed","Renamed");expect_balances();s.verify();s.select_account(1);
    auto changed=rename;changed.payee="Other";bool refused=false;try{s.edit_transactions("rename",changed,context);}catch(const std::exception&){refused=true;}
    check(refused,"A changed rename retry is refused");expect_payees("Renamed","Renamed","Renamed");
    const auto head=s.action_head();check(head && head->id=="rename","Rename is the Undo head");
    s.undo_action("undo-rename",s.preview_undo(head->id,s.action_token()));s.verify();
    expect_payees("Cafe","Shop","Taxi");
    const auto redo=s.redo_history();check(redo.size()==1,"Undo keeps one Redo");
    UndoPreview preview;preview.token=s.action_token();preview.action=redo.front();
    s.redo_action("redo-rename",preview);s.verify();s.select_account(1);expect_payees("Renamed","Renamed","Renamed");
    s.undo_action("undo-redo-rename",s.preview_undo(s.action_head()->id,s.action_token()));s.verify();s.select_account(1);
    expect_payees("Cafe","Shop","Taxi");
    auto memo=memo_request(s,ids,"Note",false);
    s.edit_transactions("memo",memo,context);s.edit_transactions("memo",memo,context);
    s.select_account(1);check(edit_row(s,{"checking",0}).memo=="Note","Checking memo");
    s.select_account(2);check(edit_row(s,{"visa",0}).memo=="Note","Visa memo");
    s.select_account(3);check(edit_row(s,{"cash",0}).memo=="Note","Cash memo");s.select_account(1);
    expect_balances();s.undo_action("undo-memo",s.preview_undo(s.action_head()->id,s.action_token()));s.verify();s.select_account(1);
    s.select_account(1);check(edit_row(s,{"checking",0}).memo.empty(),"Checking memo undone");
    s.select_account(3);check(edit_row(s,{"cash",0}).memo.empty(),"Cash memo undone");s.select_account(1);
    s.apply_category_change("food-def",{CategoryAction::create,"food","Food",{},CategoryKind::leaf},0);
    CategorySelection categories{s.account().identity,s.ledger_edit_generation(),"food",{}};
    for(const auto& id:ids)categories.selected.push_back({id,{}});
    s.assign_categories("categories",categories,context);s.assign_categories("categories",categories,context);
    for(const auto& account:std::initializer_list<std::pair<std::int64_t,imports::Occurrence>>{{1,{"checking",0}},{2,{"visa",0}},{3,{"cash",0}}}){s.select_account(account.first);const auto draft=edit_row(s,account.second);const auto& allocation=draft.transaction.allocations().front();check(allocation.category=="Food" && allocation.category_owner==FieldOwnership::manual,"Category is saved on every account");}
    s.select_account(1);
    expect_balances();check(s.account().identity==1,"Category save leaves Checking open");s.verify();
    s.undo_action("undo-categories",s.preview_undo(s.action_head()->id,s.action_token()));s.verify();s.select_account(1);
    for(const auto& account:std::initializer_list<std::pair<std::int64_t,imports::Occurrence>>{{1,{"checking",0}},{2,{"visa",0}},{3,{"cash",0}}}){s.select_account(account.first);check(edit_row(s,account.second).transaction.allocations().front().category.empty(),"Undo clears every category");}
    s.select_account(1);
    const auto category_redo=s.redo_history();check(!category_redo.empty(),"Category Undo keeps Redo");
    UndoPreview category_preview;category_preview.token=s.action_token();category_preview.action=category_redo.front();
    s.redo_action("redo-categories",category_preview);s.verify();s.select_account(1);
    for(const auto& account:std::initializer_list<std::pair<std::int64_t,imports::Occurrence>>{{1,{"checking",0}},{2,{"visa",0}},{3,{"cash",0}}}){s.select_account(account.first);check(edit_row(s,account.second).transaction.allocations().front().category=="Food","Redo restores every category");}
    s.select_account(1);
    s.undo_action("undo-redo-categories",s.preview_undo(s.action_head()->id,s.action_token()));s.verify();s.select_account(1);
    OperationContext cancel;int writes=0;cancel.progress=[&](auto phase){if(phase=="Updating selected transactions" && ++writes==2)cancel.request();};
    bool cancelled=false;try{s.edit_transactions("cancel-rename",selection_request(s,LedgerSelectionAction::rename_payee,ids,"Cancelled"),cancel);}catch(const OperationCancelled&){cancelled=true;}
    check(cancelled && writes==2 && !s.review_outcome("cancel-rename"),"Cancelling a cross-account rename saves nothing");
    expect_payees("Cafe","Shop","Taxi");expect_balances();
    auto bad=selection_request(s,LedgerSelectionAction::rename_payee,ids,"Missing");bad.selected.push_back({"missing",0});
    refused=false;try{OperationContext rejected;s.edit_transactions("bad",bad,rejected);}catch(const std::exception&){refused=true;}
    check(refused && !s.review_outcome("bad"),"A missing row rejects the whole selection");expect_payees("Cafe","Shop","Taxi");
    refused=false;std::string message;try{OperationContext rejected;s.edit_transactions("delete-mixed",selection_request(s,LedgerSelectionAction::remove,ids),rejected);}catch(const std::exception& error){refused=true;message=error.what();}
    s.select_account(1);check(refused && message=="Import belongs to another account; refresh the account view" && edit_row(s,{"checking",0}).payee=="Cafe","Delete stays inside one account");
    refused=false;message.clear();try{OperationContext rejected;s.edit_transactions("restore-mixed",selection_request(s,LedgerSelectionAction::restore_imported,ids),rejected);}catch(const std::exception& error){refused=true;message=error.what();}
    check(refused && message=="Select transactions from one account for a group edit.","Restore stays inside one account");
    s.select_account(1);s.ingest("split","!Type:Bank\nD02/01/2026\nT-30.00\nPSplit shop\nS\n$-10.00\nS\n$-20.00\n^\n",qif::DateOrder::dmy);s.accept_all("accept-split",false);s.select_account(1);
    const auto checking_balance=s.balance().units();
    CategorySelection mixed{s.account().identity,s.ledger_edit_generation(),"food",{{{"visa",0},{}},{{"split",0},{}}}};
    refused=false;try{OperationContext rejected;s.assign_categories("split-category",mixed,rejected);}catch(const std::exception&){refused=true;}
    s.select_account(2);check(refused && !s.review_outcome("split-category") && edit_row(s,{"visa",0}).transaction.allocations().front().category.empty(),"A split row rejects the category save for every account");
    s.select_account(1);check(s.balance().units()==checking_balance,"The failed category save leaves the balance");s.verify();
    {
        auto t=ImportStore::create(dir/"cross-transfer","test","Checking",cad,"2026-01-01");
        t.opening(0,"2026-01-01",Money(0,cad));
        t.ingest("checking",source("Market","-40.00"),qif::DateOrder::dmy);
        t.create_account(2,"Savings",cad,"2026-01-01");t.select_account(2);t.opening(0,"2026-01-01",Money(0,cad));
        t.ingest("savings",source("Market","-25.00"),qif::DateOrder::dmy);
        t.create_account(3,"Visa",cad,"2026-01-01");t.select_account(3);t.opening(0,"2026-01-01",Money(0,cad));
        t.ingest("visa",source("Market","-10.00"),qif::DateOrder::dmy);
        t.create_account(4,"Cash",usd,"2026-01-01");t.select_account(4);t.opening(0,"2026-01-01",Money(0,usd));
        t.ingest("cash",source("Market","-7.00"),qif::DateOrder::dmy);
        t.select_account(1);
        const auto request=[&](std::int64_t account,const char* batch,const char* link,std::int64_t destination){
            t.select_account(account);
            const auto row=*t.row({batch,0}).draft;const auto& allocation=row.transaction.allocations().front();
            TransferRequest value{};value.action=TransferAction::retarget;value.mode=1;value.link=link;value.kept=std::string(link)+"-kept";value.expected_sequence=t.transfer_sequence();
            value.left=transfers::AllocationFact{{account,{batch,0},allocation.identity},allocation.amount,row.date,transfers::State::draft,true,false,false};
            value.generated=transfers::Endpoint{destination,{"~transfer-"+std::string(link),0},"generated"};
            value.generated_currency=(destination==4?usd:cad).definition_id();value.payee=row.payee;value.memo=row.memo;
            for(const auto& item:t.batches())if(item.id==batch)value.batch_revision=item.revision;
            return value;
        };
        bool refused=false;std::string message;
        try{OperationContext rejected;t.assign_transfer_batch("same",{request(3,"visa","same",3)},rejected);}catch(const std::exception& error){refused=true;message=error.what();}
        t.select_account(3);check(refused && message=="One selected transaction is already in the destination account. Nothing was changed." && !t.review_outcome("same") && t.balance().units()==-1000 && t.transfers().empty(),"A destination row refuses every transfer");
        refused=false;message.clear();
        try{OperationContext rejected;t.assign_transfer_batch("currency",{request(1,"checking","currency-checking",3),request(4,"cash","currency-cash",3)},rejected);}catch(const std::exception& error){refused=true;message=error.what();}
        check(refused && message=="These accounts use different currencies. Nothing was changed." && !t.review_outcome("currency"),"A currency mismatch refuses every transfer");
        t.select_account(1);check(t.balance().units()==-4000,"Checking is unchanged");
        t.select_account(4);check(t.balance().units()==-700,"Cash is unchanged");
        t.select_account(3);check(t.transfers().empty() && t.balance().units()==-1000,"Visa gained nothing");
        const auto assigned=std::vector<TransferRequest>{request(1,"checking","checking",3),request(2,"savings","savings",3)};
        OperationContext cancel;int writes=0;cancel.progress=[&](auto phase){if(phase=="Assigning transfers" && ++writes==2)cancel.request();};
        bool cancelled=false;try{t.assign_transfer_batch("cancel",assigned,cancel);}catch(const OperationCancelled&){cancelled=true;}
        check(cancelled && writes==2 && !t.review_outcome("cancel"),"Cancelling the second account saves nothing");
        t.select_account(3);check(t.balance().units()==-1000 && t.current_ledger().size()==1,"Visa keeps only its imported row");
        OperationContext context;t.assign_transfer_batch("assign",assigned,context);t.assign_transfer_batch("assign",assigned,context);
        t.select_account(1);check(t.balance().units()==-4000,"Checking origin stays");
        t.select_account(2);check(t.balance().units()==-2500,"Savings origin stays");
        t.select_account(3);check(t.balance().units()==5500 && t.transfers().size()==2,"Visa receives both opposite amounts");
        t.select_account(1);t.undo_review("undo-cross-transfer");
        t.select_account(3);
        std::size_t activeLinks=0;for(const auto& value:t.transfers())if(!value.link.unresolved && value.link.origin.state!=transfers::State::removed && value.link.destination.state!=transfers::State::removed)++activeLinks;
        check(t.balance().units()==-1000 && t.current_ledger().size()==1 && activeLinks==0,"One Undo removes both transfers");
        t.select_account(1);check(t.balance().units()==-4000,"Checking survives Undo");t.verify();
    }
    std::cout<<"Cross-account category, memo, payee, and transfer passed\n";
}
std::size_t active_links(ImportStore& store) {
    std::size_t count=0;
    for(const auto& value:store.transfers())if(!value.link.unresolved && value.link.origin.state!=transfers::State::removed && value.link.destination.state!=transfers::State::removed)++count;
    return count;
}
std::size_t open_link_questions(ImportStore& store) {
    std::size_t count=0;
    for(const auto& question:store.review_sheet().questions)if(question.kind==ReviewKind::link && question.rows.size()>1)++count;
    return count;
}
std::vector<ReviewAnswer> disjoint_link_answers(ImportStore& store) {
    const auto sheet=store.review_sheet();std::vector<ReviewAnswer> answers;std::set<imports::Occurrence> used;
    for(const auto& question:sheet.questions) {
        if(question.kind!=ReviewKind::link || question.rows.size()<2 || used.contains(question.rows.front().identity))continue;
        const ReviewTransaction* partner=nullptr;
        for(std::size_t i=1;i<question.rows.size();++i)if(!used.contains(question.rows[i].identity) && !question.rows[i].suggested_left_allocation.empty() && !question.rows[i].suggested_right_allocation.empty()){partner=&question.rows[i];break;}
        if(!partner)continue;
        ReviewAnswer answer;answer.action=ReviewAction::link;answer.generation=sheet.generation;answer.question=question.key;answer.selected={question.rows.front().identity,partner->identity};answer.left_allocation=partner->suggested_left_allocation;answer.right_allocation=partner->suggested_right_allocation;
        used.insert(answer.selected.begin(),answer.selected.end());answers.push_back(std::move(answer));
    }
    return answers;
}
void mirror_transfer_fixture(ImportStore& store) {
    const Currency cad("CAD");store.opening(0,"2026-01-01",Money(0,cad));store.create_account(2,"Savings",cad,"2026-01-01");store.select_account(2);store.opening(0,"2026-01-01",Money(0,cad));
    store.ingest("in","!Type:Bank\nD01/01/2026\nT10.00\nPIncoming 0\n^\nD01/01/2026\nT10.00\nPIncoming 1\n^\n",qif::DateOrder::dmy);store.select_account(1);
    store.ingest("out","!Type:Bank\nD01/01/2026\nT-10.00\nPOutgoing 0\n^\nD01/01/2026\nT-10.00\nPOutgoing 1\n^\n",qif::DateOrder::dmy);
}
std::vector<ReviewAnswer> waiting_transfer_answers(ImportStore& store) {
    const auto sheet=store.review_sheet();std::vector<ReviewAnswer> answers;
    for(const auto& q:sheet.questions)if(q.waiting_account){
        ReviewAnswer answer;
        answer.generation=sheet.generation;answer.question=q.key;answer.action=ReviewAction::accept_missing;
        answers.push_back(std::move(answer));
    }
    return answers;
}
void link_batch_tests(const std::filesystem::path& dir) {
    const Currency cad("CAD");
    {
        auto store=ImportStore::create(dir/"one","test","Checking",cad,"2026-01-01");mirror_transfer_fixture(store);
        const auto answers=disjoint_link_answers(store);check(answers.size()==2,"Two disjoint transfer pairs");
        const auto before=store.balance();OperationContext context;store.merge_review_batch("one",{answers.front()},context);
        check(active_links(store)==1 && open_link_questions(store)==1 && store.balance()==before,"One selected pair leaves the other question");
        store.verify();store.undo_review("undo-one");check(active_links(store)==0 && open_link_questions(store)==2,"Undo of one selected pair restores both questions");store.verify();
    }
    {
        auto store=ImportStore::create(dir/"both","test","Checking",cad,"2026-01-01");mirror_transfer_fixture(store);
        const auto answers=disjoint_link_answers(store);check(answers.size()==2,"Batch has both pairs");
        const auto before=store.balance();const auto head=store.action_head()->id;OperationContext context;
        const auto saved=store.merge_review_batch("links",answers,context);
        check(saved.linked_pairs==2 && store.review_outcome("links")->linked_pairs==2 && active_links(store)==2 && open_link_questions(store)==0,"Both checked pairs link in one save");
        check(store.balance()==before && store.action_head()->id=="links" && store.action_display_label(*store.action_head())=="Link","The selection is one Link action");
        OperationContext retry;store.merge_review_batch("links",answers,retry);check(active_links(store)==2,"Exact retry does not link again");
        auto changed=answers;changed[1].selected[1]=answers[0].selected[1];bool refused=false;try{OperationContext again;store.merge_review_batch("links",changed,again);}catch(const std::exception&){refused=true;}
        check(refused && active_links(store)==2,"A changed retry is refused");store.verify();
        store.undo_action("undo-links",store.preview_undo("links",store.action_token()));
        check(store.action_head()->id==head && active_links(store)==0 && open_link_questions(store)==2 && store.balance()==before,"One Undo restores both questions");store.verify();
        UndoPreview redo;redo.token=store.action_token();redo.action=store.redo_history().front();store.redo_action("redo-links",redo);store.verify();
        check(store.action_head()->id=="redo-links" && active_links(store)==2 && store.review_outcome("redo-links")->linked_pairs==2,"Redo links the same pairs");
    }
    {
        auto store=ImportStore::create(dir/"overlap","test","Checking",cad,"2026-01-01");mirror_transfer_fixture(store);
        auto answers=disjoint_link_answers(store);answers[1].selected[1]=answers[0].selected[1];
        bool refused=false;try{OperationContext context;store.merge_review_batch("overlap",answers,context);}catch(const std::exception&){refused=true;}
        check(refused && !store.review_outcome("overlap") && active_links(store)==0 && open_link_questions(store)==2,"A shared transaction saves nothing");store.verify();
    }
    {
        auto store=ImportStore::create(dir/"cancel","test","Checking",cad,"2026-01-01");mirror_transfer_fixture(store);
        const auto answers=disjoint_link_answers(store);const auto head=store.action_head()->id;
        OperationContext cancelled;cancelled.progress=[&](auto phase){if(phase=="Applying transfer decisions, 2 of 2")cancelled.request();};
        bool stopped=false;try{store.merge_review_batch("cancel-links",answers,cancelled);}catch(const OperationCancelled&){stopped=true;}
        check(stopped && !store.review_outcome("cancel-links") && active_links(store)==0 && open_link_questions(store)==2 && store.action_head()->id==head,"Cancel saves neither pair");store.verify();
    }
    for(int mode=0;mode<2;++mode) {
        auto store=ImportStore::create(dir/("decisions-"+std::to_string(mode)),"test","Checking",cad,"2026-01-01");mirror_transfer_fixture(store);
        auto answers=disjoint_link_answers(store);answers[0].action=ReviewAction::not_linked;answers[0].selected.clear();
        if(mode){answers[1].action=ReviewAction::not_linked;answers[1].selected.clear();}
        const auto before=store.balance();const auto head=store.action_head()->id;
        OperationContext cancelled;cancelled.progress=[&](auto phase){if(phase=="Applying transfer decisions, 2 of 2")cancelled.request();};
        bool stopped=false;try{store.merge_review_batch("cancel-decisions",answers,cancelled);}catch(const OperationCancelled&){stopped=true;}
        check(stopped && !store.review_outcome("cancel-decisions") && open_link_questions(store)==2 && active_links(store)==0 && store.action_head()->id==head,"Cancellation restores rejections and links together");
        auto stale=answers;stale.back().generation--;
        bool refused=false;try{OperationContext c;store.merge_review_batch("stale-decisions",stale,c);}catch(const std::exception&){refused=true;}
        check(refused && open_link_questions(store)==2 && !store.review_outcome("stale-decisions"),"Stale decision saves nothing");
        OperationContext context;const auto saved=store.merge_review_batch("decisions",answers,context);
        check(saved.linked_pairs==(mode?0u:1u) && store.review_outcome("decisions")->linked_pairs==saved.linked_pairs && open_link_questions(store)==0 && store.balance()==before,"Mixed or rejection-only batch applies exactly the decisions");
        store.verify();OperationContext retry;store.merge_review_batch("decisions",answers,retry);
        auto changed=answers;changed.front().action=ReviewAction::link;
        refused=false;try{OperationContext c;store.merge_review_batch("decisions",changed,c);}catch(const std::exception&){refused=true;}
        check(refused,"Changed decision retry refused");
        store.undo_action("undo-decisions",store.preview_undo("decisions",store.action_token()));store.verify();
        check(store.action_head()->id==head && open_link_questions(store)==2 && active_links(store)==0,"One Undo restores all decisions");
        UndoPreview redo;redo.token=store.action_token();redo.action=store.redo_history().front();store.redo_action("redo-decisions",redo);store.verify();
        check(open_link_questions(store)==0 && active_links(store)==(mode?0u:1u),"Redo replays rejections as well as links");
    }
    {
        constexpr std::size_t count=105;
        auto store=ImportStore::create(dir/"waiting-batch","test","Checking",cad,"2026-01-01");
        store.opening(0,"2026-01-01",Money(0,cad));store.create_account(2,"Savings",cad,"2026-01-01");
        store.select_account(2);store.opening(0,"2026-01-01",Money(0,cad));store.select_account(1);
        std::string records="!Type:Bank\n";
        for(std::size_t i=0;i<count;++i)records+=(i%2?"D02/01/2026\nT20.00\n":"D01/01/2026\nT-10.00\n")+std::string("PRepeated transfer\nL[Savings]\n^\n");
        store.ingest("waiting",records,qif::DateOrder::dmy);
        const auto answers=waiting_transfer_answers(store);
        check(answers.size()==count,"Every repeated transfer has its own waiting card");
        const auto before=store.balance(),accepted=store.committed_balance();
        store.select_account(2);const auto destination=store.balance(),destination_accepted=store.committed_balance();store.select_account(1);
        const auto head=store.action_head()->id;
        auto stale=answers;stale.back().generation--;
        bool refused=false;try{OperationContext c;store.merge_review_batch("stale-waiting",stale,c);}catch(const storage::ImportError&){refused=true;}
        check(refused && !store.review_outcome("stale-waiting"),"Stale unmatched batch is refused");
        OperationContext cancelled;
        cancelled.progress=[&](auto phase){if(phase=="Saving transfer decisions")cancelled.request();};
        bool stopped=false;try{store.merge_review_batch("cancel-waiting",answers,cancelled);}catch(const OperationCancelled&){stopped=true;}
        check(stopped && !store.review_outcome("cancel-waiting") && waiting_transfer_answers(store).size()==count && store.action_head()->id==head,"Cancellation rolls back all unmatched decisions");
        OperationContext context;
        const auto started=std::chrono::steady_clock::now();
        store.merge_review_batch("accept-waiting",answers,context);
        const auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-started).count();
        std::cout<<"Apply decisions for "<<count<<" unmatched transfers: "<<elapsed<<" ms\n";
        const auto check_money=[&]{
            check(store.balance()==before && store.committed_balance()==accepted,"Origin amount and status preserved");
            store.select_account(2);check(store.balance()==destination && store.committed_balance()==destination_accepted,"Destination amount and status preserved");store.select_account(1);
        };
        check_money();store.verify();
        check(waiting_transfer_answers(store).empty() && store.action_head()->id=="accept-waiting" && store.action_display_label(*store.action_head())=="Transfer decisions","Waiting cards save together as one transfer decision action");
        store.undo_action("undo-waiting",store.preview_undo("accept-waiting",store.action_token()));
        check(waiting_transfer_answers(store).size()==count && store.action_head()->id==head,"One Undo restores all waiting cards");check_money();store.verify();
        UndoPreview redo;redo.token=store.action_token();redo.action=store.redo_history().front();
        store.redo_action("redo-waiting",redo);
        check(waiting_transfer_answers(store).empty(),"Redo accepts the same waiting transfers");check_money();store.verify();
    }
    std::cout<<"Selected transfer links passed\n";
}
void decision_batch_faults(const std::filesystem::path& dir) {
    fault_vfs::install();const Currency cad("CAD");const auto base=dir/"decisions-base";std::vector<ReviewAnswer> answers;
    {auto s=ImportStore::create(base,"test","Checking",cad,"2026-01-01");mirror_transfer_fixture(s);
        s.ingest("waiting","!Type:Bank\nD15/02/2026\nT-40.00\nPSeparate payment\nL[Savings]\n^\n",qif::DateOrder::dmy);
        s.ingest("purchase-old","!Type:Bank\nD01/03/2026\nT-15.00\nPOld purchase\n^\n",qif::DateOrder::dmy);
        s.ingest("purchase-new","!Type:Bank\nD01/03/2026\nT-15.00\nPNew purchase\n^\n",qif::DateOrder::dmy);
        answers=disjoint_link_answers(s);answers.front().action=ReviewAction::not_linked;answers.front().selected.clear();
        const auto waiting=waiting_transfer_answers(s);check(waiting.size()==1,"One waiting transfer for mixed decision fault test");answers.push_back(waiting.front());
        auto merges=batch_answers(s);check(merges.size()==1,"One duplicate pair for mixed decision fault test");
        merges.front().survivor=imports::Occurrence{"purchase-old",0};
        answers.insert(answers.begin()+1,merges.front());}
    const auto saved=[](ImportStore& s){return s.review_outcome("follow").has_value();};
    const auto apply=[&](ImportStore& s){OperationContext context;s.merge_review_batch("follow",answers,context);};
    const auto verify=[&](ImportStore& s,bool done){s.verify();s.select_account(1);
        check(active_links(s)==(done?2u:1u) && open_link_questions(s)==(done?0u:2u) &&
              waiting_transfer_answers(s).size()==(done?0u:1u) && batch_answers(s).size()==(done?0u:1u),
              "Merge, rejection, link and unmatched acceptance are atomic");
        check(s.balance().units()==(done?-7500:-9000),"Checking balance agrees with the mixed batch");
        s.select_account(2);check(s.balance().units()==6000,"Savings balance survives mixed decision faults");s.select_account(1);
    };
    {
        const auto trial=dir/"decisions-cancel";std::filesystem::copy_file(base,trial);
        auto s=ImportStore::open(trial,"test");const auto previous=s.action_head()->id;
        auto invalid=answers;invalid.back().question="missing";
        OperationContext context;bool rejected=false;
        try{s.merge_review_batch("follow",invalid,context);}catch(const storage::ImportError&){rejected=true;}
        check(rejected && !saved(s) && s.action_head()->id==previous,"An invalid final decision rolls back the whole mixed batch");
        verify(s,false);
        OperationContext cancelled;cancelled.progress=[&](auto phase){if(phase=="Saving Review decisions")cancelled.request();};
        bool stopped=false;try{s.merge_review_batch("follow",answers,cancelled);}catch(const OperationCancelled&){stopped=true;}
        check(stopped && !saved(s) && s.action_head()->id==previous,"Cancellation after all decisions were staged saves nothing");
        verify(s,false);
    }
    const auto verify_saved=[&](ImportStore& s){const auto done=saved(s);verify(s,done);check((s.action_head()->id=="follow")==done,"Undo publication is atomic with decisions");};
    const int positions = fault_vfs::sweep(2000, [&](int nth) {const auto trial=dir/"decisions-trial";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);bool fired;
        {auto s=ImportStore::open(trial,"test");fault_vfs::arm(nth,nth%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{apply(s);}catch(...){if(!fault_vfs::fired)throw;}fired=fault_vfs::fired;fault_vfs::disarm();}
        {auto s=ImportStore::open(trial,"test");verify_saved(s);apply(s);check(saved(s),"Decision batch retry saves once");apply(s);verify_saved(s);s.undo_action("undo",s.preview_undo("follow",s.action_token()));verify(s,false);}
        return fired;
    });
    check(positions>0 && positions<1999,"Decision batch fault sweep completed");
    for(const auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}){
        const auto trial=dir/"decisions-crash";std::filesystem::copy_file(base,trial,std::filesystem::copy_options::overwrite_existing);
        const auto child=fork();check(child>=0,"fork");if(child==0){try{auto s=ImportStore::open(trial,"test");s.observer([&](auto at){if(at==phase)_exit(71);});apply(s);_exit(72);}catch(...){_exit(73);}}
        int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71,"Decision batch commit interrupted");
        auto s=ImportStore::open(trial,"test");check(saved(s)==(phase==storage::ImportPhase::after_commit),"Decision batch durable outcome");verify_saved(s);apply(s);s.undo_action("undo",s.preview_undo("follow",s.action_token()));verify(s,false);
    }
    std::cout<<"Mixed Review decision fault positions: "<<positions<<"\n";
}

void rejected_merge_faults(const std::filesystem::path& dir) {
    fault_vfs::install();
    const Currency cad("CAD");
    const auto baseline=dir/"rejected-merge";
    ReviewAnswer answer;
    {
        auto store=ImportStore::create(baseline,"test","Checking",cad,"2026-01-01");
        store.opening(0,"2026-01-01",Money(0,cad));
        store.create_account(2,"Savings",cad,"2026-01-01");
        store.ingest("out","!Type:Bank\nD01/02/2026\nT-10.00\nPOutgoing\nL[Savings]\n^\n",qif::DateOrder::dmy);
        store.select_account(2);
        store.opening(0,"2026-01-01",Money(0,cad));
        store.ingest("in","!Type:Bank\nD01/02/2026\nT10.00\nPIncoming\nL[Checking]\n^\n",qif::DateOrder::dmy);
        answer=disjoint_link_answers(store).at(0);
        answer.action=ReviewAction::not_linked;
        store.answer_review("reject",answer);
        check(open_link_questions(store)==0,"Rejection hides the pair");
        test_session::close_reopen(store,baseline,"test");
        const auto links=store.transfers();
        const auto extra=[&](int account){
            const auto found=std::find_if(links.begin(),links.end(),[&](const auto& link){return link.link.destination.endpoint.account==account;});
            check(found!=links.end(),"The extra entry exists");
            return found->link.destination.endpoint.entry;
        };
        store.select_account(1);
        const auto in_checking=store.preview_rejected_transfer_merge({{"out",0},extra(1)});
        store.select_account(2);
        const auto preview=store.preview_rejected_transfer_merge({extra(2),{"in",0}});
        check(in_checking.questions.size()==1 && preview.questions.size()==1,"A rejected pair can be merged from either account after a clean close");
        const auto& question=preview.questions.front();
        answer.generation=preview.generation;
        answer.question=question.key;
        answer.action=ReviewAction::link;
        answer.selected={question.rows.front().identity,question.rows.back().identity};
        answer.left_allocation=question.rows.back().suggested_left_allocation;
        answer.right_allocation=question.rows.back().suggested_right_allocation;
        auto stale=answer;
        --stale.generation;
        bool refused=false;
        try{store.answer_review("stale",stale);}catch(const storage::ImportError&){refused=true;}
        check(refused && !store.review_outcome("stale"),"A stale Merge preview saves nothing");
        auto automatic=answer;
        automatic.automatic=true;
        refused=false;
        try{store.answer_automatic_review("automatic",automatic);}catch(const storage::ImportError&){refused=true;}
        check(refused && !store.review_outcome("automatic"),"An automatic answer cannot override the rejection");
    }
    const auto verify=[](ImportStore& store,bool merged){
        store.verify();
        check(store.review_outcome("merge-rejected").has_value()==merged,"The Merge receipt matches the durable result");
        check(open_link_questions(store)==0,"The pair stays out of suggestions before and after Merge");
        for(const auto account:{1,2}){
            store.select_account(account);
            check(store.current_ledger().size()==(merged?1u:2u),"The two extra entries are retired together");
            check(store.balance().units()==(account==1?-1:1)*(merged?1000:2000),"Both account balances reconcile after interruption");
        }
        if(merged)check(store.action_head() && store.action_head()->id=="merge-rejected" &&
                        store.action_display_label(*store.action_head())=="Merge","Merge publishes one Undo action");
    };
    for(const auto error:{SQLITE_FULL,SQLITE_IOERR_WRITE}){
        const auto trial=dir/("rejected-write-"+std::to_string(error));
        std::filesystem::copy_file(baseline,trial);
        {
            auto store=ImportStore::open(trial,"test");
            fault_vfs::arm(1,error);
            try{store.answer_review("merge-rejected",answer);}catch(const std::exception&){}
            const bool fired=fault_vfs::fired;
            fault_vfs::disarm();
            check(fired,"The injected write failed");
        }
        auto store=ImportStore::open(trial,"test");
        verify(store,false);
        store.answer_review("merge-rejected",answer);
        store.answer_review("merge-rejected",answer);
        verify(store,true);
        store.undo_action("undo-merge",store.preview_undo("merge-rejected",store.action_token()));
        check(store.current_ledger().size()==2 && open_link_questions(store)==0,"Undo restores the extra entries and the rejection");
        store.verify();
    }
    for(const auto phase:{storage::ImportPhase::before_commit,storage::ImportPhase::after_commit}){
        const auto trial=dir/("rejected-crash-"+std::to_string(static_cast<int>(phase)));
        std::filesystem::copy_file(baseline,trial);
        const auto child=fork();
        check(child>=0,"fork");
        if(child==0){
            try{
                auto store=ImportStore::open(trial,"test");
                store.observer([&](auto at){if(at==phase)_exit(71);});
                store.answer_review("merge-rejected",answer);
                _exit(72);
            }catch(...){_exit(73);}
        }
        int status=0;
        check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71,"Merge was interrupted at the expected commit boundary");
        auto store=ImportStore::open(trial,"test");
        verify(store,phase==storage::ImportPhase::after_commit);
        if(phase==storage::ImportPhase::after_commit){
            store.unmerge("separate-payment",{{"in",0}});
            check(open_link_questions(store)==1,"After Unmerge, the superseded rejection does not hide the pair");
            store.verify();
        }
    }
}

int main(int argc,char** argv){
    char folder[]="/tmp/ispentit-review-sheet-XXXXXX";const auto dir=mkdtemp(folder);if(!dir)return 2;const auto path=std::filesystem::canonical(dir)/"data";
    try{
        if(argc>1 && std::string(argv[1])=="follow"){follow_link_tests(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="decision_faults"){decision_batch_faults(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="rejected_merge_faults"){rejected_merge_faults(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="link_batch"){link_batch_tests(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="follow_faults"){follow_link_faults(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="automatic_faults"){automatic_review_faults(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="automatic"){automatic_review_tests(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="acceptance_order"){acceptance_order_tests(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="deletion_faults"){deletion_faults(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="audit_eviction"){audit_eviction_tests(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="deletion_benchmark"){deletion_benchmark(std::filesystem::canonical(dir),argc>2?std::stoi(argv[2]):15000);std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="deletion"){linked_deletion_tests(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="large_review"){large_review_batch_tests(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="large_selection"){large_selection_tests(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="selection"){selection_edit_tests(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="cross_account"){cross_account_selection_tests(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="memo"){selection_memo_tests(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="selection_faults"){selection_edit_faults(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="editor"){editor_tests(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="editor_faults"){editor_faults(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="release"){release_tests(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="ledger_faults"){ledger_duplicate_faults(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="memo_cache_faults"){editor_faults(std::filesystem::canonical(dir),true);std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="ledger_cache"){ledger_cache_tests(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="ledger"){ledger_duplicate_tests(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="assignment"){assignment_tests(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="assignment_faults"){assignment_faults(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="batch"){batch_tests(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="decisions"){decision_workload(std::filesystem::canonical(dir),argc>2?std::stoi(argv[2]):1000);std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="generation"){generation_workload(std::filesystem::canonical(dir),argc>2?std::stoi(argv[2]):120);std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="policy_faults"){policy_faults(std::filesystem::canonical(dir),argc>2?std::stoi(argv[2]):0,argc>3?std::stoi(argv[3]):6);std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="benchmark"){review_benchmark(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="policy"){policy_tests(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1 && std::string(argv[1])=="adjacent"){adjacent_day_tests(std::filesystem::canonical(dir));std::filesystem::remove_all(dir);return 0;}
        if(argc>1){fault_tests(std::filesystem::canonical(dir),argc>2?std::stoi(argv[2]):0,argc>3?std::stoi(argv[3]):8);std::filesystem::remove_all(dir);return 0;}
        const auto cad=Currency("CAD");
        {
            auto store=ImportStore::create(path,"test","Visa",cad,"2026-01-01");store.opening(0,"2026-01-01",Money(0,cad));
            store.ingest("a",source("One"),qif::DateOrder::dmy);store.accept_all("accept-a");
            store.ingest("b",source("Two"),qif::DateOrder::dmy);
            check(store.review_sheet().questions.size()==1,"One duplicate question");
            answer(store,"merge-one",ReviewAction::merge,{{"a",0},{"b",0}});
            check(store.current_ledger().size()==1,"Merge one posting");check(store.review_sheet().questions.empty(),"Merged question gone");store.verify();
            bool collision=false;try{store.undo_review("merge-one");}catch(const storage::ImportError&){collision=true;}check(collision,"Answer identity cannot be reused for Undo");
            store.undo_review("undo-one");check(store.current_ledger().size()==2,"Undo restores posting");store.verify();
            answer(store,"no-one",ReviewAction::separate,{},imports::Occurrence{"a",0});check(store.current_ledger().size()==2,"No never merges despite extraneous survivor");check(store.review_sheet().questions.empty(),"No saved");store.verify();
            store.undo_review("undo-no");check(store.review_sheet().questions.size()==1,"No undo restores question");
            answer(store,"merge-two",ReviewAction::merge,{{"a",0},{"b",0}});store.verify();
        }
        {
            auto store=ImportStore::open(path,"test");check(store.current_ledger().size()==1,"Reopen merged");
            store.ingest("c",source("Two","-10.00","changed export"),qif::DateOrder::dmy);check(store.import_result("c").already_present==1,"Alternative representation recognized");store.verify();
        }
        const auto many=std::filesystem::canonical(dir)/"many";std::size_t outstanding=0;
        {
            auto store=ImportStore::create(many,"test","Visa",cad,"2026-01-01");store.opening(0,"2026-01-01",Money(0,cad));store.create_account(2,"Checking",cad,"2026-01-01");store.select_account(2);store.opening(0,"2026-01-01",Money(0,cad));
            for(int account=1;account<=2;++account){store.select_account(account);std::string first="!Type:Bank\n",second=first;
                for(int i=0;i<26;++i){first+=source("A"+std::to_string(i),"-"+std::to_string(i+1)+".00").substr(11);second+=source("B"+std::to_string(i),"-"+std::to_string(i+1)+".00").substr(11);}
                store.ingest("a"+std::to_string(account),first,qif::DateOrder::dmy);store.ingest("b"+std::to_string(account),second,qif::DateOrder::dmy);
            }
            store.ingest("invalid",source("Invalid","bad"),qif::DateOrder::dmy);const auto sheet=store.review_sheet();outstanding=sheet.questions.size();check(outstanding==53,"52 comparisons and one failed record");
            store.select_account(1);check(store.review_sheet().questions.size()==outstanding,"Count independent of account");(void)store.row({"b1",0});check(store.review_sheet().questions.size()==outstanding,"Inspection preserves count");
            try{store.accept_all("blocked");check(false,"Commit must require decisions");}catch(const ispentit::storage::ImportError&){}check(store.review_sheet().questions.size()==outstanding,"Commit preserves count");store.verify();
        }
        {auto store=ImportStore::open(many,"test");check(store.review_sheet().questions.size()==outstanding,"Reopen preserves count");}
        const auto groups=std::filesystem::canonical(dir)/"groups";
        {
            auto store=ImportStore::create(groups,"test","Visa",cad,"2026-01-01");store.opening(0,"2026-01-01",Money(0,cad));
            store.ingest("first",source("A")+source("A").substr(11),qif::DateOrder::dmy);
            store.ingest("second",source("B")+source("B").substr(11),qif::DateOrder::dmy);
            check(store.review_sheet().questions.at(0).rows.size()==4,"Four row group");
            answer(store,"partial",ReviewAction::merge,{{"first",1},{"second",1}},imports::Occurrence{"first",1});
            check(store.review_sheet().questions.at(0).rows.size()==2,"Two remaining rows stay");store.verify();
            answer(store,"remainder",ReviewAction::merge,{{"first",0},{"second",0}},imports::Occurrence{"first",0});
            check(store.review_sheet().questions.empty(),"Both groups resolved");store.verify();
            store.undo_review("undo-remainder");store.undo_review("undo-partial");check(store.review_sheet().questions.at(0).rows.size()==4,"Repeated Undo restores group");store.verify();
            answer(store,"all-separate",ReviewAction::separate);store.accept_all("accept-separate");
            store.ingest("third",source("C"),qif::DateOrder::dmy);
            const auto q=store.review_sheet().questions.at(0);std::vector<imports::Occurrence> ids;for(const auto& row:q.rows)ids.push_back(row.identity);
            answer(store,"committed-group",ReviewAction::merge,ids,imports::Occurrence{"first",0});check(store.current_ledger().size()==1,"Committed group survivor");store.verify();
            store.undo_review("undo-committed");check(store.current_ledger().size()==5,"Committed group Undo");store.verify();
        }
        {auto store=ImportStore::open(groups,"test");store.verify();}
        const auto barrier=std::filesystem::canonical(dir)/"undo-barrier";
        {
            auto store=ImportStore::create(barrier,"test","Visa",cad,"2026-01-01");store.opening(0,"2026-01-01",Money(0,cad));
            store.ingest("first",source("A")+source("A").substr(11),qif::DateOrder::dmy);
            store.ingest("second",source("B")+source("B").substr(11),qif::DateOrder::dmy);
            answer(store,"partial",ReviewAction::merge,{{"first",1},{"second",1}},imports::Occurrence{"first",1});
            store.ingest("intervening",source("Unrelated","-99.00"),qif::DateOrder::dmy);
            check(!store.review_sheet().can_undo,"Intervening mutation disables older Undo");
            answer(store,"remainder",ReviewAction::merge,{{"first",0},{"second",0}},imports::Occurrence{"first",0});
            store.undo_review("undo-remainder");check(!store.review_sheet().can_undo,"Undo must not cross an earlier mutation barrier");
            bool refused=false;try{store.undo_review("unsafe");}catch(const storage::ImportError&){refused=true;}check(refused,"Earlier Undo refused");store.verify();
        }
        const auto replacement=std::filesystem::canonical(dir)/"replacement";
        {
            auto store=ImportStore::create(replacement,"test","Checking",cad,"2026-01-01");store.opening(0,"2026-01-01",Money(0,cad));store.create_account(2,"Visa",cad,"2026-01-01");store.select_account(2);store.opening(0,"2026-01-01",Money(0,cad));store.select_account(1);
            store.ingest("origin",source("Payment")+"",qif::DateOrder::dmy);TransferRequest r{};r.action=TransferAction::from_draft;r.link="generated";r.origin=imports::Occurrence{"origin",0};r.allocation="source-0";r.destination=2;r.expected_sequence=store.transfer_sequence();store.apply_transfer("generate",r);store.accept_all("accept-generated",true);
            store.select_account(2);store.ingest("bank",source("Bank payment","10.00"),qif::DateOrder::dmy);check(store.balance().units()==2000,"Generated and bank before replacement");
            answer(store,"replace-generated",ReviewAction::link,{{"bank",0},{"origin",0}});check(store.balance().units()==1000,"Generated placeholder retired");store.verify();
            store.undo_review("undo-replacement");check(store.balance().units()==2000,"Replacement Undo restores generated");store.verify();
        }
        {auto store=ImportStore::open(replacement,"test");store.verify();}
        const auto links=std::filesystem::canonical(dir)/"links";
        {
            auto store=ImportStore::create(links,"test","Checking",cad,"2026-01-01");store.opening(0,"2026-01-01",Money(0,cad));
            store.create_account(2,"Wise",cad,"2026-01-01");store.select_account(2);store.opening(0,"2026-01-01",Money(0,cad));store.ingest("in",source("Transfer","10.00"),qif::DateOrder::dmy);
            store.select_account(1);store.ingest("out",std::string("!Type:Bank\nD01/01/2026\nT-10.40\nPTransfer\nL[Wise]\n^\n"),qif::DateOrder::dmy);
            const auto sheet=store.review_sheet();const auto it=std::find_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& q){return q.kind==ReviewKind::link;});check(it!=sheet.questions.end(),"Fee link question");
            ReviewAnswer a;a.question=it->key;a.generation=sheet.generation;a.action=ReviewAction::link;a.selected={{"out",0},{"in",0}};a.split_difference=true;store.answer_review("link-fee",a);
            check(store.balance().units()==-1040,"Fee total preserved");check(store.row({"out",0}).draft->transaction.allocations().size()==2,"Fee split created");store.verify();
            store.undo_review("undo-fee");check(store.row({"out",0}).draft->transaction.allocations().size()==1,"Fee split undone");store.verify();
        }
        {auto store=ImportStore::open(links,"test");store.verify();}
        for(const bool accepted:{false,true}) {
            const auto cleanup=std::filesystem::canonical(dir)/(accepted?"cleanup-accepted":"cleanup-drafts");
            {auto store=ImportStore::create(cleanup,"test","Visa",cad,"2026-01-01");store.opening(0,"2026-01-01",Money(0,cad));
            store.ingest("a",source("One"),qif::DateOrder::dmy);if(accepted)store.accept_all("accept");store.ingest("b",source("Two"),qif::DateOrder::dmy);
            answer(store,"merge-cleanup",ReviewAction::merge,{{"a",0},{"b",0}},imports::Occurrence{"a",0});
            test_session::close_reopen(store,cleanup,"test");store.rollback_account("rollback",store.rollback_review().token);check(store.current_ledger().size()==(accepted?1:0),"Rollback preserves accepted survivor only");check(!store.review_sheet().can_undo,"Rollback clears Review stack");store.verify();}
            auto store=ImportStore::open(cleanup,"test");store.verify();
        }
        const auto splits=std::filesystem::canonical(dir)/"split-exact";
        {
            auto store=ImportStore::create(splits,"test","Checking",cad,"2026-01-01");store.opening(0,"2026-01-01",Money(0,cad));
            store.ingest("out",source("Payment","-10.00"),qif::DateOrder::dmy);
            store.create_account(2,"Wise",cad,"2026-01-01");store.select_account(2);store.opening(0,"2026-01-01",Money(0,cad));
            store.ingest("in","!Type:Bank\nD01/01/2026\nT11.50\nPReceipt\nSUncategorized\n$10.00\nSOther\n$1.50\n^\n",qif::DateOrder::dmy);
            const auto before=*store.row({"in",0}).draft;const auto aa=before.transaction.allocations();
            const auto sheet=store.review_sheet();const auto q=std::find_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& x){return x.kind==ReviewKind::link;});check(q!=sheet.questions.end(),"Exact split counterpart despite different totals");
            ReviewAnswer a;a.question=q->key;a.generation=sheet.generation;a.action=ReviewAction::link;a.selected={{"out",0},{"in",0}};
            if(q->rows.front().identity.batch=="in")a.left_allocation=aa[0].identity;else a.right_allocation=aa[0].identity;
            store.answer_review("split-link",a);check(store.balance().units()==1150,"Split total preserved");store.verify();store.undo_review("undo-split");store.verify();
        }
        std::filesystem::remove_all(dir);std::cout<<"Review sheet passed\n";return 0;
    }catch(const storage::ImportError& e){std::cerr<<e.what()<<" code="<<e.code()<<"\n";std::filesystem::remove_all(dir);return 1;}catch(const std::exception& e){std::cerr<<e.what()<<"\n";std::filesystem::remove_all(dir);return 1;}
}
