#include <ispentit/import_store.hpp>
#include <algorithm>
#include <filesystem>
#include <initializer_list>
#include <iostream>
#include <unistd.h>
#include "fault_vfs.hpp"
#include "session_test_helpers.hpp"
#include <sys/wait.h>

using namespace ispentit;
using namespace ispentit::app;
using ispentit::storage::ImportStore;
namespace {
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
std::string source(std::string_view payee){return "!Type:Bank\nD01/01/2026\nT-10.00\nP"+std::string(payee)+"\n^\n";}
void edit(ImportStore& store,std::string_view operation,const imports::Occurrence& id,std::string_view payee) {
    const auto row=store.row(id);auto draft=*row.draft;draft.payee=payee;draft.payee_owner=FieldOwnership::manual;
    const auto batches=store.batches();
    const auto batch=std::find_if(batches.begin(),batches.end(),[&](const auto& value){return value.id==id.batch;});
    check(batch!=batches.end(),"Missing batch");
    store.edit_transaction(operation,id,batch->revision,store.transaction_accepted(id)?std::optional<EntryToken>{store.committed_entry(id).token}:std::nullopt,draft);
}
bool cycle_redo=false;
void undo(ImportStore& store,std::string_view operation,std::string_view expected) {
    if(std::getenv("ISPENTIT_TEST_TRACE"))std::cerr<<"Undo "<<expected<<"\n";
    const auto head=store.action_head();check(head && head->id==expected,"Unexpected Undo head");
    store.undo_action(operation,store.preview_undo(head->id,store.action_token()));store.verify();
    if(cycle_redo && head->kind!=ActionKind::import){
        const auto redo=store.redo_history();check(!redo.empty(),"Undo prepares Redo");
        UndoPreview preview;preview.token=store.action_token();preview.action=redo.front();
        const auto id="redo-"+std::to_string(preview.token.epoch);
        if(std::getenv("ISPENTIT_TEST_TRACE"))std::cerr<<"Redo "<<expected<<" as "<<id<<"\n";
        store.redo_action(id,preview);if(std::getenv("ISPENTIT_TEST_TRACE"))std::cerr<<"Verify redo\n";store.verify();
        check(store.action_head() && store.action_head()->id==id,"Redo creates a new action");
        store.redo_action(id,preview);store.verify();
        if(std::getenv("ISPENTIT_TEST_TRACE"))std::cerr<<"Undo replay\n";
        store.undo_action("undo-"+id,store.preview_undo(id,store.action_token()));store.verify();
    }
}

UndoPreview redo_preview(ImportStore& store) {
    const auto history=store.redo_history();check(!history.empty(),"Redo available");
    UndoPreview preview;preview.token=store.action_token();preview.action=history.front();return preview;
}
void linear_stack(const std::filesystem::path& directory) {
    const auto path=directory/"linear.db";
    int expected_format=1;
    {
        auto store=ImportStore::create(path,"synthetic","Checking",Currency("CAD"),"2026-01-01");
        expected_format=store.rules_supported()?2:69;
        store.ingest("import",source("Original"),qif::DateOrder::dmy);
        edit(store,"first",{"import",0},"First");edit(store,"second",{"import",0},"Second");
        store.undo_action("u2",store.preview_undo("second",store.action_token()));
        store.undo_action("u1",store.preview_undo("first",store.action_token()));
        check(store.redo_history().size()==2 && store.redo_history()[0].id=="first","Redo order is oldest undone first");
        const auto before=store.action_token();const auto preview=redo_preview(store);
        store.observer([](storage::ImportPhase phase){if(phase==storage::ImportPhase::before_commit)throw std::runtime_error("synthetic failure");});
        bool failed=false;try{store.redo_action("r1",preview);}catch(const std::runtime_error&){failed=true;}store.observer({});
        check(failed && store.action_token()==before && store.redo_history().size()==2 && store.row({"import",0}).draft->payee=="Original","Failed Redo preserves both stacks and data");
        store.redo_action("r1",preview);store.verify();check(store.row({"import",0}).draft->payee=="First","Redo restores the first result");
        store.redo_action("r1",preview);check(store.redo_history().size()==1,"Retry does not pop the next Redo");
        auto conflict=preview;conflict.action.id="different";failed=false;try{store.redo_action("r1",conflict);}catch(const storage::ImportError&){failed=true;}check(failed,"Conflicting Redo retry refused");
        const auto second=redo_preview(store);
        store.observer([](storage::ImportPhase phase){if(phase==storage::ImportPhase::after_commit)throw std::runtime_error("synthetic lost acknowledgement");});
        failed=false;try{store.redo_action("r2",second);}catch(const std::runtime_error&){failed=true;}store.observer({});
        check(failed && store.redo_action_outcome("r2",second) && store.redo_history().empty() && store.row({"import",0}).draft->payee=="Second","Lost acknowledgement publishes the committed Redo exactly once");
        store.redo_action("r2",second);store.verify();
        store.undo_action("ur2",store.preview_undo("r2",store.action_token()));
        auto row=store.row({"import",0});store.edit_transaction("noop",row.identity,store.batches().front().revision,{},*row.draft);
        check(store.redo_history().size()==1,"No-op preserves Redo");
        const auto stale=redo_preview(store);store.rename_account("rename","Renamed");
        check(store.redo_history().empty() && store.action_head()->id=="r1","Definition save clears Redo and preserves Undo");
        failed=false;try{store.redo_action("stale",stale);}catch(const storage::ImportError&){failed=true;}check(failed,"Stale Redo cannot overwrite a new mutation");
        store.undo_action("ur1",store.preview_undo("r1",store.action_token()));
        check(store.redo_history().size()==1,"Undo remains available after a definition save");
        store.undo_action("ui",store.preview_undo("import",store.action_token()));
        check(store.redo_history().empty() && !store.action_head(),"Import Undo is not redoable and clears descendants");
        imports::DraftRow manual{"2026-01-02","Manual","",Transaction::manual(Money(-250,Currency("CAD")),{{"","",Money(-250,Currency("CAD"))}})};
        store.create_manual("manual",manual);edit(store,"manual-edit",{"manual",0},"Edited manual");
        store.undo_action("ume",store.preview_undo("manual-edit",store.action_token()));store.undo_action("um",store.preview_undo("manual",store.action_token()));
        store.redo_action("new-manual",redo_preview(store));store.redo_action("new-edit",redo_preview(store));store.verify();
        check(store.row({"new-manual",0}).draft->payee=="Edited manual" && store.current_ledger().size()==1,"Redo remaps edits to the newly created manual identity");
        const auto history=store.account_change_history(0,0,50,{});check(history.actions.size()==2 && history.actions.front().undoable && !history.actions.back().undoable,"History displays the linear file-wide stack");
        store.undo_action("last",store.preview_undo("new-edit",store.action_token()));
        store.observer([](storage::ImportPhase phase){if(phase==storage::ImportPhase::before_commit)throw std::runtime_error("synthetic close failure");});
        failed=false;try{store.certify({});}catch(const std::runtime_error&){failed=true;}store.observer({});
        check(failed && store.redo_history().size()==1,"Failed close preserves Redo");store.verify();
    }
    {
        auto store=ImportStore::open(path,"synthetic");store.verify();
        check(store.redo_history().empty() && store.action_head()->id=="new-manual","Unclean reopen preserves Undo but forgets Redo");
        store.undo_action("after-reopen",store.preview_undo("new-manual",store.action_token()));
        check(!store.redo_history().empty(),"Recovered Undo can prepare new Redo");store.certify({});check(store.redo_history().empty(),"Successful close clears Redo");
    }
    sqlite3* db=nullptr;check(sqlite3_open(path.c_str(),&db)==SQLITE_OK,"Open synthetic schema check");check(sqlite3_key(db,"synthetic",9)==SQLITE_OK,"Unlock synthetic schema check");
    sqlite3_stmt* version=nullptr;check(sqlite3_prepare_v2(db,"PRAGMA user_version",-1,&version,nullptr)==SQLITE_OK && sqlite3_step(version)==SQLITE_ROW && sqlite3_column_int(version,0)==expected_format,"Redo keeps the existing schema version");sqlite3_finalize(version);sqlite3_close(db);
}
void check_sweep_selection() {
    constexpr int journal = SQLITE_OPEN_MAIN_JOURNAL, db = SQLITE_OPEN_MAIN_DB;
    for (int pages : {6, 9, 10}) {
        std::vector<fault_vfs::Event> events{{journal,512,0}};
        for (int r = 0; r < pages; ++r) {
            const int off = 512 + 4104 * r;
            events.insert(events.end(), {{journal,4,off},{journal,4096,off+4},{journal,4,off+4100}});
        }
        events.insert(events.end(), {{journal,3,-1},{journal,12,0},{journal,19,-1}});
        for (int r = 0; r < pages; ++r) events.push_back({db,4096,4096 * r});
        events.push_back({db,3,-1});
        const int count = static_cast<int>(events.size());
        std::vector<int> all;
        for (int i = 1; i <= count; ++i) all.push_back(i);
        auto expected = all;
        if (pages == 9) {
            std::erase_if(expected, [](int i) { return (i >= 8 && i <= 10) || (i >= 17 && i <= 22); });
        } else if (pages == 10) {
            std::erase_if(expected, [](int i) { return (i >= 8 && i <= 13) || (i >= 20 && i <= 25); });
        }
        check(fault_vfs::select_positions(count, events, false) == expected, "Keep exact journal pairs and boundaries");
        check(fault_vfs::select_positions(count, events, true) == all, "Exhaustive sweep keeps every position");
        check(fault_vfs::select_positions(count, {}, false) == all, "Missing trace needs full sweep");
        ++events[8].offset;
        check(fault_vfs::select_positions(count, events, false) == all, "Irregular journal needs full sweep");
        --events[8].offset;
        events.back().file = journal;
        check(fault_vfs::select_positions(count, events, false) == all, "Unexpected sync needs full sweep");
    }
}

void redo_faults(const std::filesystem::path& directory) {
    check_sweep_selection();
    fault_vfs::install();const auto seed=directory/"redo-seed.db";
    {auto store=ImportStore::create(seed,"synthetic","Checking",Currency("CAD"),"2026-01-01");store.ingest("source",source("Original"),qif::DateOrder::dmy);edit(store,"edit",{"source",0},"Changed");}
    fault_vfs::sweep_both(1000, [&](bool crash, int boundary) {
        const auto file=directory/(std::string(crash?"redo-crash-":"redo-io-")+std::to_string(boundary));std::filesystem::copy_file(seed,file);bool fired=false;
        if(crash){
            const auto child=fork();check(child>=0,"fork failed");
            if(child==0){try{auto store=ImportStore::open(file,"synthetic");store.undo_action("undo",store.preview_undo("edit",store.action_token()));const auto preview=redo_preview(store);fault_vfs::arm(boundary,SQLITE_IOERR_WRITE,true,true);store.redo_action("replay",preview);_exit(0);}catch(...){_exit(72);}}
            int status=0;check(waitpid(child,&status,0)==child,"wait failed");check(WIFEXITED(status) && (WEXITSTATUS(status)==0 || WEXITSTATUS(status)==71),"Unexpected Redo crash outcome");fired=WEXITSTATUS(status)==71;
        } else {
            auto store=ImportStore::open(file,"synthetic");store.undo_action("undo",store.preview_undo("edit",store.action_token()));const auto preview=redo_preview(store);
            fault_vfs::arm(boundary,boundary%2?SQLITE_FULL:SQLITE_IOERR_WRITE);
            try{store.redo_action("replay",preview);}catch(const std::exception&){if(!fault_vfs::fired)throw;}
            fired=fault_vfs::fired;fault_vfs::disarm();store.verify();
            const bool saved=store.row({"source",0}).draft->payee=="Changed";
            check(store.redo_history().empty()==saved,"Redo availability follows durable commit under I/O failure");
            check(store.action_head()->id==(saved?"replay":"source"),"Redo action and result commit together under I/O failure");
        }
        {auto recovered=ImportStore::open(file,"synthetic");recovered.verify();const auto payee=recovered.row({"source",0}).draft->payee;check(payee=="Original" || payee=="Changed","Recovery never exposes partial Redo");check(recovered.action_head()->id==(payee=="Changed"?"replay":"source"),"Recovered financial state and action agree");check(recovered.redo_history().empty(),"Crash/reopen forgets pending Redo");check(recovered.balance().units()==-1000,"Redo failure never changes money");recovered.certify({});}
        std::filesystem::remove(file);
        return fired;
    });
}
void redo_dependencies(const std::filesystem::path& directory) {
    {
        auto store=ImportStore::create(directory/"redo-category.db","synthetic","Checking",Currency("CAD"),"2026-01-01");
        store.apply_category_change("category",{CategoryAction::create,"food","Food",{},CategoryKind::leaf},store.category_catalog().revision);
        Allocation allocation{"Food","",Money(-250,Currency("CAD"))};allocation.category_binding=CategoryBinding{"food",store.category_catalog().revision};
        imports::DraftRow draft{"2026-01-02","Manual","",Transaction::manual(allocation.amount,{allocation})};
        store.create_manual("manual",draft);
        store.apply_category_change("rename-category",{CategoryAction::rename,"food","Meals",{},CategoryKind::leaf},store.category_catalog().revision);
        store.undo_action("undo-manual",store.preview_undo("manual",store.action_token()));
        store.redo_action("redo-manual",redo_preview(store));store.verify();
        check(store.row({"redo-manual",0}).draft->transaction.allocations().front().category_binding==allocation.category_binding,"Redo preserves a historical category binding after a definition change");
        store.ingest("import",source("Imported"),qif::DateOrder::dmy);
        auto row=*store.row({"import",0}).draft;auto splits=row.transaction.allocations();splits.front().category="Meals";splits.front().category_binding=CategoryBinding{"food",store.category_catalog().revision};splits.front().category_owner=FieldOwnership::manual;row.transaction=row.transaction.corrected(row.transaction.effective_total(),splits);
        store.edit_transaction("assign",{"import",0},0,{},row);
        store.apply_category_change("archive-category",{CategoryAction::archive,"food",{}, {},CategoryKind::leaf},store.category_catalog().revision);
        store.undo_action("undo-assign",store.preview_undo("assign",store.action_token()));
        store.redo_action("redo-assign",redo_preview(store));store.verify();
        check(store.row({"import",0}).draft->transaction.allocations().front().category_binding==splits.front().category_binding,"Redo restores an assignment archived before Undo");
    }
    const auto corrupted=directory/"redo-category-corrupt.db";std::filesystem::copy_file(directory/"redo-category.db",corrupted);
    sqlite3* db=nullptr;check(sqlite3_open(corrupted.c_str(),&db)==SQLITE_OK,"Open synthetic Redo corruption fixture");check(sqlite3_key(db,"synthetic",9)==SQLITE_OK,"Unlock synthetic Redo corruption fixture");
    check(sqlite3_exec(db,"DROP TRIGGER allocation_immutable; DROP TRIGGER draft_allocation_meta_immutable; UPDATE allocations SET category='Food' WHERE batch='import' AND revision=(SELECT max(revision) FROM versions WHERE batch='import'); UPDATE draft_allocation_meta SET catalog_revision=1 WHERE batch='import' AND revision=(SELECT max(revision) FROM versions WHERE batch='import')",nullptr,nullptr,nullptr)==SQLITE_OK,"Alter a replayed historical assignment");
    check(sqlite3_exec(db,"CREATE TRIGGER allocation_immutable BEFORE UPDATE ON allocations BEGIN SELECT RAISE(ABORT,'immutable'); END; CREATE TRIGGER draft_allocation_meta_immutable BEFORE UPDATE ON draft_allocation_meta BEGIN SELECT RAISE(ABORT,'immutable'); END;",nullptr,nullptr,nullptr)==SQLITE_OK,"Restore fixture schema before verification");sqlite3_close(db);
    bool refused=false;try{auto invalid=ImportStore::open(corrupted,"synthetic");invalid.verify();}catch(const storage::ImportError& error){refused=std::string_view(error.what()).find("Category assignment bypassed catalog freshness")!=std::string_view::npos;}check(refused,"A Redo fingerprint cannot authorize an altered historical assignment");
    {auto reopened=ImportStore::open(directory/"redo-category.db","synthetic");reopened.verify();check(reopened.redo_history().empty(),"Reopen loses Redo recipes and verifies historical results");reopened.certify({});}
    {auto reopened=ImportStore::open(directory/"redo-category.db","synthetic");reopened.verify();check(!reopened.action_head(),"Historical replay results survive successful close");}
    {
        auto store=ImportStore::create(directory/"redo-transfer-chain.db","synthetic","Checking",Currency("CAD"),"2026-01-01");
        store.create_account(2,"Savings",Currency("CAD"),"2026-01-01");
        TransferRequest request{};request.action=TransferAction::manual;request.link="manual-link";request.destination=2;request.amount=Money(-1000,Currency("CAD"));request.date="2026-01-01";request.expected_sequence=store.transfer_sequence();
        store.apply_transfer("transfer",request);
        request={};request.action=TransferAction::accept;request.link="manual-link";request.expected_sequence=store.transfer_sequence();store.apply_transfer("accept-side",request);
        request.action=TransferAction::commit_local;request.expected_sequence=store.transfer_sequence();store.apply_transfer("commit-side",request);
        for(const auto* id:{"commit-side","accept-side","transfer"})store.undo_action(std::string("undo-")+id,store.preview_undo(id,store.action_token()));
        for(const auto* id:{"redo-transfer","redo-accept","redo-commit"}){store.redo_action(id,redo_preview(store));store.verify();}
        check(store.redo_history().empty() && store.balance().units()==-1000,"Dependent transfer actions follow the recreated relationship identity");
        for(const auto* id:{"redo-commit","redo-accept","redo-transfer"})store.undo_action(std::string("undo-")+id,store.preview_undo(id,store.action_token()));
        check(store.balance().units()==0,"Replayed transfer chain remains undoable");store.verify();
    }
}
void run(const std::filesystem::path& path) {
    auto store=ImportStore::create(path,"synthetic","Checking",Currency("CAD"),"2026-01-01");
    store.ingest("first",source("Original"),qif::DateOrder::dmy);
    check(store.action_head()->kind==ActionKind::import,"Import must be one root");
    const imports::Occurrence id{"first",0};
    edit(store,"editA",id,"A");edit(store,"editB",id,"B");
    undo(store,"undoB","editB");check(store.row(id).draft->payee=="A","Undo B restores A");
    const auto preview=store.preview_undo("editA",store.action_token());
    store.apply_category_change("category",{CategoryAction::create,"food","Food",{},CategoryKind::leaf},store.category_catalog().revision);
    check(store.action_head()->id=="editA","Definition save preserves head");
    bool stale=false;try{store.undo_action("stale",preview);}catch(const storage::ImportError&){stale=true;}check(stale,"Definition save invalidates old preview");
    store.ingest("later",source("Later"),qif::DateOrder::dmy);
    undo(store,"undoLater","later");
    check(store.balance().units()==-1000 && store.row(id).draft->payee=="A","Import Undo preserves earlier edit and balance");
    undo(store,"undoA","editA");check(store.row(id).draft->payee=="Original","Earlier edit remains undoable");
    undo(store,"undoFirst","first");check(store.balance().units()==0 && !store.action_head(),"Whole chain unwinds");
    check(store.category_catalog().categories.size()==1,"Standalone category remains");
    imports::DraftRow manual{"2026-01-02","Manual","",Transaction::manual(Money(-250,Currency("CAD")),{{"","",Money(-250,Currency("CAD"))}})};

    const auto manual_id=store.create_manual("manual",manual);
    const auto unchanged=store.action_token();
    const auto manual_row=store.row(manual_id);store.edit_transaction("noEdit",manual_id,0,{},*manual_row.draft);
    check(store.action_token()==unchanged,"No-op edit preserves the Undo token");store.edit_transaction("noEdit",manual_id,0,{},*manual_row.draft);
    edit(store,"manualEdit",manual_id,"Changed manual");
    store.correct_opening("openingA","2026-01-01",Money(500,Currency("CAD")));
    store.rename_account("rename","Renamed checking");
    store.correct_opening("openingB","2026-01-01",Money(1000,Currency("CAD")));
    undo(store,"undoOpeningB","openingB");undo(store,"undoOpeningA","openingA");
    check(store.account().name=="Renamed checking" && store.balance().units()==-250,"Opening Undo preserves current account name");
    undo(store,"undoManualEdit","manualEdit");undo(store,"undoManual","manual");
    check(store.balance().units()==0 && !store.action_head(),"Manual creation and edit unwind together");
    store.certify({});
}
void committed(const std::filesystem::path& path) {
    auto store=ImportStore::create(path,"synthetic","Checking",Currency("CAD"),"2026-01-01");
    store.ingest("accepted",source("Accepted"),qif::DateOrder::dmy);
    const imports::Occurrence accepted{"accepted",0};
    edit(store,"beforeAccept",accepted,"Before acceptance");
    store.accept_all("accept",true);
    edit(store,"acceptedA",accepted,"A");edit(store,"acceptedB",accepted,"B");
    undo(store,"undoAcceptedB","acceptedB");undo(store,"undoAcceptedA","acceptedA");
    auto corrected=store.committed_entry(accepted).current.draft;corrected.payee="Direct";
    const auto direct_preview=store.preview_committed_change({ChangeKind::correct,accepted,corrected,{}});
    store.apply_committed_change_with_catalog("direct",direct_preview.request,direct_preview.expected,direct_preview.preview_sequence,direct_preview.catalog_revision);
    undo(store,"undoDirect","direct");
    check(store.committed_entry(accepted).current.draft.payee=="Before acceptance","Direct committed edit joins the common chain");
    const auto next=store.preview_committed_change({ChangeKind::correct,accepted,corrected,{}});
    store.apply_committed_change_with_catalog("legacyDirect",next.request,next.expected,next.preview_sequence,next.catalog_revision);
    const auto inverse=store.preview_committed_change({ChangeKind::undo,accepted,{},"legacyDirect"});
    store.apply_committed_change_with_catalog("legacyUndo",inverse.request,inverse.expected,inverse.preview_sequence,inverse.catalog_revision);
    check(store.action_head()->id=="accept","Legacy inverse pops the common action head");
    store.verify();
    const auto backup=std::filesystem::path(path.string()+"-backup");store.backup_to(backup,"synthetic");
    {auto restored=ImportStore::open(backup,"synthetic");check(restored.action_head()->id=="accept","Open-session backup retains common head");undo(restored,"backupUndoAccept","accept");check(!restored.transaction_accepted(accepted),"Restored backup can reverse acceptance");restored.verify();}
    undo(store,"undoAccept","accept");
    check(!store.transaction_accepted(accepted) && store.balance().units()==-1000,"Undo acceptance returns the same transaction to pending");
    undo(store,"undoBeforeAccept","beforeAccept");
    check(store.row(accepted).draft->payee=="Accepted","Pre-acceptance edit remains reachable");
    store.accept_all("acceptAgain",true);store.verify();
    check(store.committed_entry(accepted).current.revision>0,"Reacceptance allocates a fresh revision");
    undo(store,"undoAcceptAgain","acceptAgain");
    undo(store,"undoAcceptedImport","accepted");
    store.verify();store.certify({});
 }
void pending_acceptance(const std::filesystem::path& path) {
    {auto store=ImportStore::create(path,"synthetic","Checking",Currency("CAD"),"2026-01-01");
     store.ingest("first",source("Original"),qif::DateOrder::dmy);store.accept_all("accept",true);
     undo(store,"undoAccept","accept");store.certify({});}
    {auto store=ImportStore::open(path,"synthetic");store.verify();
     check(!store.action_head() && store.balance().units()==-1000 && !store.transaction_accepted({"first",0}),"Close/reopen keeps revoked acceptance pending");
     store.accept_all("reaccept",true);store.verify();store.certify({});}
    {auto store=ImportStore::open(path,"synthetic");store.verify();check(store.transaction_accepted({"first",0}),"Reacceptance survives close/reopen");}
}
void acceptance_decisions(const std::filesystem::path& path) {
    auto store=ImportStore::create(path,"synthetic","Checking",Currency("CAD"),"2026-01-01");
    store.ingest("first",source("Original"),qif::DateOrder::dmy);
    store.ingest("candidate",source("Candidate"),qif::DateOrder::dmy);
    const auto original=store.row({"candidate",0}).decision;
    check(original.disposition==imports::Disposition::unresolved,"Synthetic candidate requires a decision");
    store.create_account(2,"Foreign",Currency("USD"),"2026-01-01");store.select_account(2);
    imports::DraftRow manual{"2026-01-02","Manual","",Transaction::manual(Money(-250,Currency("USD")),{{"","",Money(-250,Currency("USD"))}})};
    store.create_manual("manual",manual);store.accept_all("acceptAll",true);store.verify();
    undo(store,"undoAll","acceptAll");
    check(!store.account().frozen && store.balance().units()==-250,"Foreign account returns to its pending state");
    store.select_account(1);
    check(store.row({"candidate",0}).decision.disposition==original.disposition && !store.account().frozen,"Ignore warnings Undo restores the original decision and freeze state");
    store.select_account(2);undo(store,"undoManual","manual");
    store.select_account(1);undo(store,"undoCandidate","candidate");undo(store,"undoFirst","first");store.certify({});
}

void relationships(const std::filesystem::path& path) {
    auto store=ImportStore::create(path,"synthetic","Checking",Currency("CAD"),"2026-01-01");
    store.create_account(2,"Savings",Currency("CAD"),"2026-01-01");
    TransferRequest request{};request.action=TransferAction::manual;request.link="manual-link";request.destination=2;request.amount=Money(-1000,Currency("CAD"));request.date="2026-01-01";request.expected_sequence=store.transfer_sequence();
    store.apply_transfer("transfer",request);store.verify();
    store.reassign_currency("transfer-currency",Currency("USD"));undo(store,"undoTransferCurrency","transfer-currency");
    request={};request.action=TransferAction::accept;request.link="manual-link";request.expected_sequence=store.transfer_sequence();
    store.apply_transfer("accept-side",request);store.verify();
    request.action=TransferAction::commit_local;request.expected_sequence=store.transfer_sequence();store.apply_transfer("commit-side",request);store.verify();
    store.ingest("bank",source("Bank"),qif::DateOrder::dmy);
    request={};request.action=TransferAction::propose_match;request.link="manual-link";request.expected_sequence=store.transfer_sequence();request.evidence=transfers::BankEvidence{{1,{"bank",0},"source-0"},Money(-1000,Currency("CAD")),"2026-01-01"};
    store.apply_transfer("match-bank",request);check(store.row({"bank",0}).matched_generated,"Direct match attaches bank source");store.verify();
    undo(store,"undoMatchBank","match-bank");check(!store.row({"bank",0}).matched_generated,"Undo match restores independent bank row");
    undo(store,"undoBank","bank");
    undo(store,"undoCommitSide","commit-side");undo(store,"undoAcceptSide","accept-side");undo(store,"undoTransfer","transfer");
    check(store.balance().units()==0,"Transfer chain restores balance");store.certify({});
}
void currencies(const std::filesystem::path& path) {
    auto store=ImportStore::create(path,"synthetic","Checking",Currency("CAD"),"2026-01-01");
    store.ingest("first",source("Original"),qif::DateOrder::dmy);
    edit(store,"beforeCurrency",{"first",0},"Before currency");
    store.reassign_currency("currencyA",Currency("USD"));
    edit(store,"currencyEdit",{"first",0},"Foreign currency");undo(store,"undoCurrencyEdit","currencyEdit");
    store.reassign_currency("currencyB",Currency("GBP"));undo(store,"undoCurrencyB","currencyB");undo(store,"undoCurrencyA","currencyA");
    check(store.balance()==Money(-1000,Currency("CAD")),"Currency chain restores original currency and amount");
    undo(store,"undoBeforeCurrency","beforeCurrency");store.verify();store.certify({});
}
void repair(const std::filesystem::path& path) {
    auto store=ImportStore::create(path,"synthetic","Checking",Currency("CAD"),"2026-01-01");
    store.ingest("bad","!Type:Bank\nD01/01/2026\nTbad\nPBroken\n^\n",qif::DateOrder::dmy);
    const imports::Occurrence id{"bad",0};check(!store.row(id).draft,"Repair fixture starts without a draft");
    imports::DraftRow fixed{"2026-01-01","Broken","",Transaction::repaired_import({},Money(-1000,Currency("CAD")),{{"","",Money(-1000,Currency("CAD"))}})};
    store.save(id,0,fixed);store.verify();const auto repair=store.action_head()->id;
    store.decide(id,1,{imports::Disposition::include,{}});const auto decision=store.action_head()->id;
    undo(store,"undoDecision",decision);undo(store,"undoRepair",repair);
    check(!store.row(id).draft && store.balance().units()==0,"Undo first repair returns the original failed row");
    undo(store,"undoBad","bad");store.certify({});
}

void grouped_import(const std::filesystem::path& path) {
    auto store=ImportStore::create(path,"synthetic","Checking",Currency("CAD"),"2026-01-01");
    store.ingest("earlier",source("Earlier"),qif::DateOrder::dmy);edit(store,"earlierEdit",{"earlier",0},"Saved earlier");
    const std::string bytes="!Account\nNImported account\nTBank\nB100.00\n^\n!Type:Bank\nD2026-01-02\nT-10\nPImported row\nLImported Food\n^\n";
    OperationContext capture;store.prepare_import_group("group",bytes,qif::DateOrder::dmy,{{0,2,AccountCreation{2,"Imported account",Currency("CAD"),"2026-01-01"},true}},capture);
    OperationContext materialize;store.resume_import_group("group",materialize);check(store.action_preparing(),"Initial category choice remains part of import");
    bool blocked=false;try{store.correct_opening("blocked","2026-01-01",Money(1,Currency("CAD")));}catch(const std::exception&){blocked=true;}check(blocked,"Preparing import blocks unrelated writes");
    OperationContext choose;store.resolve_import_categories("group",{"Imported Food"},choose);check(!store.action_preparing() && store.action_head()->id=="group","Category choice publishes one import action");
    store.select_account(2);edit(store,"groupEdit",{"group-account-0",0},"Edited import");undo(store,"undoGroupEdit","groupEdit");undo(store,"undoGroup","group");
    check(store.account().opening==Money(10000,Currency("CAD")) && store.accounts().size()==2 && store.category_catalog().categories.size()==1,"Import Undo retains created account, opening and category");
    store.select_account(1);undo(store,"undoEarlierEdit","earlierEdit");check(store.row({"earlier",0}).draft->payee=="Earlier","Earlier action remains reachable after grouped import removal");store.verify();store.certify({});
}

ImportStore destination_first_group(const std::filesystem::path& path) {
    const Currency cad("CAD");
    auto store=ImportStore::create(path,"synthetic","Checking",cad,"2026-01-01");
    store.opening(0,"2026-01-01",Money(0,cad));
    store.create_account(2,"Savings",cad,"2026-01-01");
    store.select_account(2);
    store.opening(0,"2026-01-01",Money(0,cad));
    store.create_account(3,"Card",cad,"2026-01-01");
    store.select_account(3);
    store.opening(0,"2026-01-01",Money(0,cad));
    const std::string bytes=
        "!Account\nNSavings\nTBank\n^\n!Type:Bank\nD2026-01-02\nT10\nPReceipt\nL[Checking]\n^\n"
        "D2026-01-04\nT-3\nPCard payment\nL[Card]\n^\n"
        "!Account\nNChecking\nTBank\n^\n!Type:Bank\nD2026-01-02\nT-10\nPPayment\nL[Savings]\n^\n"
        "!Account\nNCard\nTBank\n^\n!Type:Bank\nD2026-01-04\nT3\nPCard receipt\nL[Savings]\n^\n";
    OperationContext capture,materialize;
    store.prepare_import_group("mapped",bytes,qif::DateOrder::dmy,{{0,2,{}},{1,1,{}},{2,3,{}}},capture);
    store.resume_import_group("mapped",materialize);
    store.select_account(2);
    const auto links=store.transfers();
    std::set<std::pair<std::string,std::string>> endpoints;
    for(const auto& value:links)endpoints.emplace(value.link.origin.endpoint.entry.batch,value.link.destination.endpoint.entry.batch);
    check(links.size()==2 && endpoints.contains({"mapped-account-1","mapped-account-0"}) &&
          endpoints.contains({"mapped-account-0","mapped-account-2"}),"First batch is a destination and originates another transfer");
    store.accept_all("accept-mapped",true);
    undo(store,"undo-accept-mapped","accept-mapped");
    return store;
}

#include "import_transfer_undo_cases.inc"

void undo_destination_first_group(const std::filesystem::path& path) {
    {
        auto store=destination_first_group(path);
        store.select_account(1);
        const auto before=store.action_token();
        const auto preview=store.preview_undo("mapped",before);
        check(preview.refusal.empty() && preview.accounts.size()==3,"All three accounts are in the import Undo preview");
        store.observer([](storage::ImportPhase phase){if(phase==storage::ImportPhase::before_commit)throw std::runtime_error("Injected before import Undo commit");});
        bool failed=false;
        try {store.undo_action("undo-mapped",preview);}
        catch(const std::runtime_error& error){failed=std::string_view(error.what())=="Injected before import Undo commit";}
        store.observer({});
        check(failed,"Grouped Undo reaches the commit boundary");
        check(store.action_token()==before && !store.undo_action_outcome("undo-mapped",preview) &&
              store.account().identity==1 && store.balance().units()==-1000,"Failed Undo preserves the head, account and balance");
        store.select_account(2);
        check(store.balance().units()==700,"Failed Undo preserves the destination balance");
        store.select_account(1);
        store.observer([](storage::ImportPhase phase){if(phase==storage::ImportPhase::after_commit)throw std::runtime_error("Injected after import Undo commit");});
        failed=false;
        try {store.undo_action("undo-mapped",preview);}
        catch(const std::runtime_error& error){failed=std::string_view(error.what())=="Injected after import Undo commit";}
        store.observer({});
        check(failed && store.undo_action_outcome("undo-mapped",preview),"The saved Undo receipt resolves a lost acknowledgement");
        store.undo_action("undo-mapped",preview);
        check(!store.action_head() && store.account().identity==1 && store.current_ledger().empty() &&
              store.balance().units()==0,"Retry removes the origin and pops the import once");
        for(const auto account:{2,3}){
            store.select_account(account);
            check(store.current_ledger().empty() && store.balance().units()==0,"Undo also removes the other postings");
        }
        store.verify();
    }
    auto reopened=ImportStore::open(path,"synthetic");
    reopened.verify();
    check(!reopened.action_head() && reopened.accounts().size()==3,"Unclean reopen keeps the rollback and all accounts");
    reopened.certify({});
}

void close_after_grouped_acceptance_undo(const std::filesystem::path& path) {
    {
        auto store=destination_first_group(path);
        store.accept_all("accept-mapped-again",true);
        undo(store,"undo-accept-mapped-again","accept-mapped-again");
        const auto before=store.action_token();
        store.observer([](storage::ImportPhase phase){if(phase==storage::ImportPhase::before_commit)throw std::runtime_error("Injected before close commit");});
        bool failed=false;
        try {store.certify({});}
        catch(const std::runtime_error& error){failed=std::string_view(error.what())=="Injected before close commit";}
        store.observer({});
        check(failed && store.action_token()==before && !store.redo_history().empty(),"Failed close preserves Undo and Redo");
        store.verify();
        store.observer([](storage::ImportPhase phase){if(phase==storage::ImportPhase::after_commit)throw std::runtime_error("Injected after close commit");});
        store.certify({});
    }
    auto reopened=ImportStore::open(path,"synthetic");
    check(!reopened.action_head() && reopened.redo_history().empty(),"Successful close expires the session stacks");
    const auto groups=reopened.import_groups();
    check(groups.size()==1 && groups.front().state==GroupState::reviewing,"The grouped import remains New");
    const std::map<int,std::int64_t> balances{{1,-1000},{2,700},{3,300}};
    for(const auto& [account,balance]:balances){
        reopened.select_account(account);
        const auto rows=reopened.current_ledger();
        check(rows.size()==(account==2?2u:1u) && std::none_of(rows.begin(),rows.end(),[](const auto& row){return row.committed;}) &&
              reopened.committed_balance().units()==0 && reopened.balance().units()==balance,
              "Reopening preserves the exact New postings in all three accounts");
    }
    reopened.verify();
    reopened.accept_all("accept-after-reopen",true);
    reopened.verify();
    reopened.certify({});
}

void composed_rules(const std::filesystem::path& path) {
    auto store=ImportStore::create(path,"synthetic","Checking",Currency("CAD"),"2026-01-01");
    if(!store.rules_supported())return;
    store.ingest("first",source("Original"),qif::DateOrder::dmy);
    store.apply_category_change("category",{CategoryAction::create,"food","Food",{},CategoryKind::leaf},store.category_catalog().revision);
    RuleDefinitionImage rule;rule.identity="food-rule";rule.label="Food";rule.enabled=true;rule.expression="Original";rule.actions.category="food";
    AccountRuleRequest request{store.account().identity,store.ledger_edit_generation(),store.rule_image().revision,store.category_catalog().revision,false,false,rule.identity};
    OperationContext context;
    store.save_and_apply_rules("save-apply",{{rule}},request.ruleset_revision,request,context);
    check(store.rule_image().ordered.size()==1 && store.row({"first",0}).draft->transaction.allocations().front().category=="Food","Save and apply saves both halves");
    store.verify();undo(store,"undoApply","save-apply");
    check(store.rule_image().ordered.size()==1 && store.row({"first",0}).draft->transaction.allocations().front().category.empty(),"Undo application retains saved rule");
    const auto head=store.action_head();
    store.save_and_apply_rules("save-apply",{{rule}},request.ruleset_revision,request,context);
    check(store.action_head()->id==head->id && store.row({"first",0}).draft->transaction.allocations().front().category.empty(),"Retry after Undo cannot apply again");
    auto invalid=rule;invalid.actions.category="missing";request.generation=store.ledger_edit_generation();request.ruleset_revision=store.rule_image().revision;
    bool rejected=false;try{OperationContext failure;store.save_and_apply_rules("bad-save-apply",{{invalid}},request.ruleset_revision,request,failure);}catch(const std::exception&){rejected=true;}
    check(rejected && store.rule_image().ordered.front().actions.category=="food" && store.action_head()->id==head->id,"Invalid composed request saves neither half");
    store.verify();store.certify({});
}

void acceptance_faults(const std::filesystem::path& directory) {
    fault_vfs::install();
    for(const bool linked:{false,true}){
    const auto seed=directory/(linked?"linked-seed.db":"seed.db");
    {auto store=ImportStore::create(seed,"synthetic","Checking",Currency("CAD"),"2026-01-01");store.ingest("first",source("Original"),qif::DateOrder::dmy);
     if(linked){store.create_account(2,"Savings",Currency("CAD"),"2026-01-01");TransferRequest request{};request.action=TransferAction::manual;request.link="transfer-link";request.destination=2;request.amount=Money(-1000,Currency("CAD"));request.date="2026-01-01";request.expected_sequence=store.transfer_sequence();store.apply_transfer("transfer",request);}
     store.accept_all("accept",true);}
    fault_vfs::sweep_both(1000, [&](bool crash, int boundary) {
        const auto file=directory/(std::string(crash?"crash-":"io-")+std::to_string(boundary));std::filesystem::copy_file(seed,file);
        bool fired=false;
        if(crash){const auto child=fork();check(child>=0,"fork failed");if(child==0){try{auto store=ImportStore::open(file,"synthetic");const auto preview=store.preview_undo("accept",store.action_token());fault_vfs::arm(boundary,SQLITE_IOERR_WRITE,true,true);store.undo_action("undoAccept",preview);_exit(0);}catch(...){_exit(72);}}int status=0;check(waitpid(child,&status,0)==child,"wait failed");check(WIFEXITED(status) && (WEXITSTATUS(status)==0 || WEXITSTATUS(status)==71),"Unexpected crash child outcome");fired=WEXITSTATUS(status)==71;
        }else{{auto store=ImportStore::open(file,"synthetic");const auto preview=store.preview_undo("accept",store.action_token());fault_vfs::arm(boundary,boundary%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{store.undo_action("undoAccept",preview);}catch(const std::exception&){if(!fault_vfs::fired)throw;}fired=fault_vfs::fired;fault_vfs::disarm();}}
        {auto recovered=ImportStore::open(file,"synthetic");recovered.verify();const auto accepted=recovered.transaction_accepted({"first",0});check(recovered.action_head()->id==(accepted?"accept":linked?"transfer":"first"),"Acceptance and Undo head must commit atomically");check(recovered.balance().units()==(linked?-2000:-1000) && recovered.row({"first",0}).draft->payee=="Original","Failure preserves financial state and source");if(accepted)undo(recovered,"retryUndo","accept");recovered.certify({});}
        std::filesystem::remove(file);
        return fired;
    });
    }
}

void composed_faults(const std::filesystem::path& directory) {
    fault_vfs::install();const auto seed=directory/"composed-seed.db";
    {auto store=ImportStore::create(seed,"synthetic","Checking",Currency("CAD"),"2026-01-01");if(!store.rules_supported())return;store.ingest("first",source("Original"),qif::DateOrder::dmy);store.apply_category_change("food",{CategoryAction::create,"food","Food",{},CategoryKind::leaf},store.category_catalog().revision);}
    const auto apply=[](ImportStore& store){RuleDefinitionImage rule;rule.identity="food-rule";rule.label="Food";rule.expression="Original";rule.actions.category="food";AccountRuleRequest request{store.account().identity,store.ledger_edit_generation(),store.rule_image().revision,store.category_catalog().revision,false,false,rule.identity};OperationContext context;store.save_and_apply_rules("save-apply",{{rule}},request.ruleset_revision,request,context);};
    fault_vfs::sweep_both(1000, [&](bool crash, int boundary) {
        const auto file=directory/(std::string(crash?"compose-crash-":"compose-io-")+std::to_string(boundary));std::filesystem::copy_file(seed,file);bool fired=false;
        if(crash){const auto child=fork();check(child>=0,"fork failed");if(child==0){try{auto store=ImportStore::open(file,"synthetic");fault_vfs::arm(boundary,SQLITE_IOERR_WRITE,true,true);apply(store);_exit(0);}catch(...){_exit(72);}}int status=0;check(waitpid(child,&status,0)==child,"wait failed");check(WIFEXITED(status) && (WEXITSTATUS(status)==0 || WEXITSTATUS(status)==71),"Unexpected composed crash outcome");fired=WEXITSTATUS(status)==71;}
        else{{auto store=ImportStore::open(file,"synthetic");fault_vfs::arm(boundary,boundary%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{apply(store);}catch(const std::exception&){if(!fault_vfs::fired)throw;}fired=fault_vfs::fired;fault_vfs::disarm();}}
        {auto recovered=ImportStore::open(file,"synthetic");recovered.verify();const bool saved=!recovered.rule_image().ordered.empty();const bool applied=recovered.row({"first",0}).draft->transaction.allocations().front().category=="Food";check(saved==applied && recovered.action_head()->id==(saved?"save-apply":"first"),"Definition and application commit atomically");if(!saved)apply(recovered);undo(recovered,"undoApply","save-apply");check(recovered.rule_image().ordered.size()==1 && recovered.balance().units()==-1000,"Composed Undo retains definition and money");recovered.certify({});}
        std::filesystem::remove(file);
        return fired;
    });
}

app::AccountHistoryPage history_page(ImportStore& store,std::int64_t account,std::optional<imports::Occurrence> focus={}) {
    return store.account_change_history(account,0,50,focus);
}
const app::HistoryActionView* find_action(const app::AccountHistoryPage& page,std::string_view id) {
    for(const auto& action:page.actions) if(action.id==id) return &action;
    return nullptr;
}
void rename_payees(ImportStore& store,std::string_view operation,const std::vector<imports::Occurrence>& selected,std::string_view payee) {
    OperationContext context;
    store.edit_transactions(operation,{LedgerSelectionAction::rename_payee,store.account().identity,store.ledger_edit_generation(),selected,std::string(payee),false,{},false},context);
}
void change_history(const std::filesystem::path& path) {
    {
        auto store=ImportStore::create(path.string()+"-dirty","synthetic","Checking",Currency("CAD"),"2026-01-01");
        store.ingest("keep",source("Keep"),qif::DateOrder::dmy);
    }
    {auto store=ImportStore::open(path.string()+"-dirty","synthetic");
     check(store.action_head() && store.action_head()->label=="Import file","Uncertified reopen keeps the chain");
     const auto page=history_page(store,store.account().identity);
     check(page.actions.size()==1 && page.actions.front().count==1,"History remains after an uncertified close");
     store.certify({});}
    std::string payee;
    {
    auto store=ImportStore::create(path,"synthetic","Checking",Currency("CAD"),"2026-01-01");
    std::string rows="!Type:Bank\n";
    for(int i=0;i<4;++i) rows+="D01/01/2026\nT-10.00\nPOriginal\n^\n";
    store.ingest("four",rows,qif::DateOrder::dmy);
    auto imported=history_page(store,1);
    check(imported.actions.size()==1 && imported.actions.front().label=="Import file" && imported.actions.front().count==4,"Four imported rows are one Import file action");
    for(const auto& action:imported.actions) check(action.label!="Correct opening","Creation opening is not an Undo action");
    std::vector<imports::Occurrence> four;
    for(int i=0;i<4;++i) four.push_back({"four",static_cast<std::size_t>(i)});
    rename_payees(store,"rename4",four,"Renamed");
    auto renamed=history_page(store,1);
    check(renamed.actions.front().id=="rename4" && renamed.actions.front().label=="Rename payee" && renamed.actions.front().count==4,"One rename is one row");
    check(renamed.actions.front().changes.size()==1 && renamed.actions.front().changes.front().field=="Payee" && renamed.actions.front().changes.front().before_text=="Original" && renamed.actions.front().changes.front().after_text=="Renamed","Payee before and after");
    check(renamed.actions.front().balance.change.units==0 && !renamed.actions.front().balance.change.definition.empty(),"Payee-only balance change is zero");
    check(renamed.actions.front().members.size()==4,"The rename lists its transactions");
    for(const auto& member:renamed.actions.front().members) check(member.state=="New","New transactions stay marked New");
    bool import_listed=false;
    for(const auto& action:renamed.actions) if(action.label=="Import file"){import_listed=true;check(!action.lists_transactions && action.members.empty(),"Import does not list each transaction");}
    check(import_listed && store.action_head()->id=="rename4","Undo is available only while the rename is newest");
    edit(store,"one",{"four",0},"One");
    auto later=history_page(store,1);
    check(later.actions.front().id=="one" && store.action_head()->id=="one" && find_action(later,"rename4"),"A later edit hides Undo of the rename");
    undo(store,"undoOne","one");
    auto restored=history_page(store,1);
    check(store.action_head()->id=="rename4" && !find_action(restored,"one"),"Undoing the edit restores the rename and drops the edit");
    store.accept_all("accept4",true);
    auto accepted=history_page(store,1);
    check(accepted.actions.front().label=="Accept transactions" && !accepted.actions.front().lists_transactions,"Acceptance is its own row");
    const auto* earlier=find_action(accepted,"rename4");
    check(earlier && earlier->members.size()==4,"The earlier rename remains");
    for(const auto& member:earlier->members) check(member.state=="Accepted","Accepted mark follows the transaction");
    if(store.bulk_supported()) {
        store.apply_category_change("food",{CategoryAction::create,"food","Food",{},CategoryKind::leaf},store.category_catalog().revision);
        const auto preview=store.preview_bulk({ChangeKind::correct,four,"food",{}});
        store.apply_bulk("bulk-food",preview);
        const auto bulk=history_page(store,1);
        check(bulk.actions.front().label=="Change category" && bulk.actions.front().id=="bulk-food","A bulk category change is one row");
        check(store.action_head()->label=="Edit transactions" && store.action_display_label(*store.action_head())=="Change category","Display label replaces the stored bulk label");
        bool category=false;for(const auto& change:bulk.actions.front().changes) if(change.field=="Category" && change.after_text=="Food") category=true;
        check(category,"Category before and after");
    }
    store.ingest("extra",source("Fresh"),qif::DateOrder::dmy);
    rename_payees(store,"mixed",{{"extra",0},{"four",0}},"Mixed");
    auto mixed=history_page(store,1);
    check(mixed.actions.front().id=="mixed" && mixed.actions.front().count==2,"Mixed New and Accepted rename is one row");
    bool saw_new=false,saw_accepted=false;
    for(const auto& member:mixed.actions.front().members){if(member.state=="New")saw_new=true;if(member.state=="Accepted")saw_accepted=true;}
    check(saw_new && saw_accepted,"Each transaction keeps its own mark");
    store.create_account(2,"Savings",Currency("CAD"),"2026-01-01");
    const std::string both="!Account\nNChecking\nTBank\n^\n!Type:Bank\nD01/01/2026\nT-10.00\nPLeft\n^\n!Account\nNSavings\nTBank\n^\n!Type:Bank\nD01/01/2026\nT-5.00\nPRight\n^\n";
    OperationContext capture,materialize;store.prepare_import_group("both",both,qif::DateOrder::dmy,{{0,1,{}},{1,2,{}}},capture);store.resume_import_group("both",materialize);
    auto checking=history_page(store,1);const auto* import_both=find_action(checking,"both");
    check(import_both && import_both->label=="Import file" && import_both->count==2 && !import_both->lists_transactions,"One import names every account and lists no transactions");
    check(import_both->accounts.size()==2 && import_both->accounts[0]=="Checking" && import_both->accounts[1]=="Savings","Both accounts are named");
    check(find_action(history_page(store,2),"both"),"The import appears in the other account");
    store.select_account(2);edit(store,"other",{"both-account-1",0},"Other side");store.select_account(1);
    auto hidden=history_page(store,1);
    check(store.action_head()->id=="other" && !find_action(hidden,"other"),"A newer action in another account is not a row here");
    check(history_page(store,1,imports::Occurrence{"four",0}).focus=="mixed","History focus selects the newest action that includes the transaction");
    bool refused=false;
    for(const auto& change:store.committed_changes()) {
        if(change.identity!=imports::Occurrence{"four",0}) continue;
        try {store.preview_committed_change({ChangeKind::undo,change.identity,{},change.operation});}
        catch(const storage::ImportError& error) {if(std::string(error.what()).find("cannot be undone individually")!=std::string::npos){refused=true;break;}}
    }
    check(refused,"A member of a selection cannot be undone alone");
    if(store.rules_supported()) {
        if(!store.bulk_supported()) store.apply_category_change("food",{CategoryAction::create,"food","Food",{},CategoryKind::leaf},store.category_catalog().revision);
        store.ingest("cafeearly",source("Cafe"),qif::DateOrder::dmy);
        RuleDefinitionImage rule;rule.identity="cafe-rule";rule.label="Cafe";rule.enabled=true;rule.expression="Cafe";rule.actions.category="food";
        OperationContext saved;store.save_rules("save-cafe-rule",{{rule}},store.rule_image().revision,saved);
        OperationContext cafe_capture,cafe_resume;
        store.prepare_import_group("cafegroup","!Type:Bank\nD02/01/2026\nT-3.00\nPCafe\n^\n",qif::DateOrder::dmy,{{0,1,{}}},cafe_capture);
        store.resume_import_group("cafegroup",cafe_resume);
        const auto during=history_page(store,1);
        for(const auto& action:during.actions) check(action.kind!=ActionKind::rule_application,"Rules that run during an import are not their own row");
        check(store.action_head()->id=="cafegroup","The import remains the newest action");
        check(store.row({"cafegroup-account-0",0}).draft->transaction.allocations().front().category=="Food","The saved rule still runs during the import");
        AccountRuleRequest request{store.account().identity,store.ledger_edit_generation(),store.rule_image().revision,store.category_catalog().revision,false,false,rule.identity};
        OperationContext apply;store.save_and_apply_rules("apply-cafe",{{rule}},request.ruleset_revision,request,apply);
        const auto applied=history_page(store,1);
        check(applied.actions.front().id=="apply-cafe" && applied.actions.front().label=="Apply rules","A later Apply rules action is its own row");
        undo(store,"undoCafe","apply-cafe");
        check(store.rule_image().ordered.size()==1 && store.row({"cafeearly",0}).draft->transaction.allocations().front().category.empty(),"Undo keeps the saved rule and restores the transaction");
    }
    bool invalid=false;try{store.account_change_history(1,-1,50,{});}catch(const storage::ImportError&){invalid=true;}check(invalid,"Invalid Undo history page");
    bool missing=false;try{store.account_change_history(99,0,50,{});}catch(const storage::ImportError& error){missing=std::string(error.what()).find("not in the file")!=std::string::npos;}check(missing,"Missing account is refused");
    payee=store.committed_entry({"four",0}).current.draft.payee;
    const auto backup=path.string()+"-backup";store.backup_to(backup,"synthetic");
    {auto restored_file=ImportStore::open(backup,"synthetic");check(restored_file.action_head() && !history_page(restored_file,1).actions.empty(),"Opening a backup keeps the list");}
    store.certify({});
    }
    {auto reopened=ImportStore::open(path,"synthetic");check(!reopened.action_head() && history_page(reopened,1).actions.empty(),"Close and reopen clears the list");check(reopened.committed_entry({"four",0}).current.draft.payee==payee,"The payee change remains");}
}

std::string payee_of(ImportStore& store,const imports::Occurrence& id) {
    if(store.transaction_accepted(id))return store.committed_entry(id).current.draft.payee;
    return store.row(id).draft->payee;
}
std::string bank_rows(std::initializer_list<const char*> payees) {
    std::string rows="!Type:Bank\n";
    for(const auto* payee:payees) rows+=std::string("D01/01/2026\nT-10.00\nP")+payee+"\n^\n";
    return rows;
}
bool refuses_latest(ImportStore& store,std::string_view id) {
    try{store.preview_undo(id,store.action_token());}catch(const storage::ImportError& error){return std::string(error.what()).find("Undo the latest action first.")!=std::string::npos;}
    return false;
}
bool import_listed(ImportStore& store,std::string_view source) {
    const auto imports=store.undoable_imports();
    return std::any_of(imports.begin(),imports.end(),[&](const auto& item){return item.source==source;});
}
void held_import_undo(const std::filesystem::path& directory) {
{
    auto store=ImportStore::create(directory/"held-import.db","synthetic","Checking",Currency("CAD"),"2026-01-01");
    const std::string coffee="D01/02/2026\nT-1\nPCoffee\n^\n";
    const std::string changed="D01/02/2026\nT-1.00\nPCoffee\nMAnother export\n^\n";
    store.ingest("base",coffee,qif::DateOrder::dmy);
    store.accept_all("accept",true);
    const auto beforeHold=history_page(store,1);
    const auto* open=find_action(beforeHold,"base");
    check(open && open->undoable,"Import Undo is available before another import holds its transactions");
    store.ingest("again",changed,qif::DateOrder::dmy);
    check(store.row({"again",0}).decision.duplicate_of==imports::Occurrence{"base",0},"The later import holds the original transaction");
    const auto held=history_page(store,1);
    const auto* base=find_action(held,"base");
    const auto* again=find_action(held,"again");
    const auto* accept=find_action(held,"accept");
    check(base && !base->undoable && base->undo_wait=="Undo the later Import file before this can be undone.","Change history names the later import to undo first");
    check(again && again->undoable,"The holding import can be undone");
    check(accept && accept->undoable,"Acceptance can still be undone");
    const auto blocked=store.preview_connected_undo("base",store.action_token());
    check(blocked.refusal=="Undo the other import before undoing this change.","Undo and the button use the same refusal");
    const auto balance=store.balance();
    bool failed=false;
    try{store.undo_connected("blocked",blocked);}catch(const storage::ImportError& error){failed=std::string(error.what()).find("Undo the other import before undoing this change.")!=std::string::npos;}
    check(failed && store.balance()==balance && store.action_head() && store.action_head()->id=="again","A refused Undo writes nothing");
    const auto acceptance=store.preview_connected_undo("accept",store.action_token());
    check(acceptance.refusal.empty(),"Acceptance Undo does not remove the held import");
    store.undo_connected("undoAccept",acceptance);
    check(!store.transaction_accepted({"base",0}) && !import_listed(store,"base") && import_listed(store,"again"),"Review omits the import another import still holds");
    const auto stillHeld=history_page(store,1);
    const auto* still=find_action(stillHeld,"base");
    check(still && !still->undoable,"Change history still omits Undo after acceptance is undone");
    undo(store,"undoAgain","again");
    const auto released=history_page(store,1);
    const auto* releasedBase=find_action(released,"base");
    check(import_listed(store,"base") && releasedBase && releasedBase->undoable,"Undo returns after the other import is undone");
    const auto ready=store.preview_connected_undo("base",store.action_token());
    check(ready.refusal.empty() && ready.lines.back().id=="base","Confirming Undo removes the import");
    store.undo_connected("undoBase",ready);
    check(store.current_ledger().empty() && store.balance().units()==0,"The import leaves the ledger");
    store.verify();
    store.certify({});
}
    auto reopened=ImportStore::open(directory/"held-import.db","synthetic");
    check(reopened.current_ledger().empty() && reopened.balance().units()==0 && reopened.batches().empty(),"Close collects the retired import");
    reopened.verify();
}
void older_acceptance_undo(const std::filesystem::path& directory) {
    auto store=ImportStore::create(directory/"older-accept.db","synthetic","Checking",Currency("CAD"),"2026-01-01");
    store.ingest("first","!Type:Bank\nD01/01/2026\nT-10.00\nPFirst\n^\nD02/01/2026\nT-5.00\nPSecond\n^\n",qif::DateOrder::dmy);
    store.accept_all("acceptFirst",true);
    check(store.account().frozen,"Acceptance freezes the account");
    store.ingest("second","D03/01/2026\nT-2.00\nPLater\n^\n",qif::DateOrder::dmy);
    store.accept_all("acceptSecond",true);
    const auto preview=store.preview_connected_undo("acceptFirst",store.action_token());
    bool includesLater=false;for(const auto& line:preview.lines)if(line.id=="acceptSecond")includesLater=true;
    check(preview.refusal.empty() && !includesLater,"The earlier acceptance undoes without the later one");
    const auto page=history_page(store,1);
    const auto* earlier=find_action(page,"acceptFirst");
    check(earlier && earlier->undoable && earlier->undo_wait.empty(),"The earlier acceptance can be undone");
    store.undo_connected("undoOlder",preview);
    check(!store.transaction_accepted({"first",0}) && !store.transaction_accepted({"first",1}),"The earlier transactions return to New");
    check(store.transaction_accepted({"second",0}) && store.account().frozen,"The later acceptance keeps the account frozen");
    store.verify();
    store.undo_connected("undoLater",store.preview_connected_undo("acceptSecond",store.action_token()));
    check(!store.transaction_accepted({"second",0}) && !store.account().frozen,"The last acceptance thaws the account");
    store.verify();
}
void older_acceptance_undo_many_accounts(const std::filesystem::path& directory) {
    auto store=ImportStore::create(directory/"many-accept.db","synthetic","Checking",Currency("CAD"),"2026-01-01");
    store.create_account(2,"Savings",Currency("CAD"),"2026-01-01");
    store.create_account(3,"Card",Currency("CAD"),"2026-01-01");
    const std::string first="!Account\nNChecking\nTBank\n^\n!Type:Bank\nD01/01/2026\nT-10.00\nPOne\n^\nD02/01/2026\nT-4.00\nPTwo\n^\n!Account\nNSavings\nTBank\n^\n!Type:Bank\nD01/01/2026\nT-5.00\nPSave\n^\n!Account\nNCard\nTBank\n^\n!Type:Bank\nD01/01/2026\nT-7.00\nPCard\n^\n";
    OperationContext capture,materialize;
    store.prepare_import_group("wide",first,qif::DateOrder::dmy,{{0,1,{}},{1,2,{}},{2,3,{}}},capture);
    store.resume_import_group("wide",materialize);
    store.accept_all("acceptWide",true);
    for(const auto id:{(std::int64_t)1,(std::int64_t)2,(std::int64_t)3}){store.select_account(id);check(store.account().frozen,"Each accepted account is frozen");}
    store.select_account(1);
    store.ingest("later","D03/01/2026\nT-2.00\nPLater\n^\n",qif::DateOrder::dmy);
    store.accept_all("acceptLater",true);
    const auto preview=store.preview_connected_undo("acceptWide",store.action_token());
    bool includesLater=false;for(const auto& line:preview.lines)if(line.id=="acceptLater")includesLater=true;
    check(preview.refusal.empty() && !includesLater && find_action(history_page(store,1),"acceptWide")->undoable,"The wide acceptance can be undone on its own");
    store.undo_connected("undoWide",preview);
    check(!store.transaction_accepted({"wide-account-0",0}) && !store.transaction_accepted({"wide-account-1",0}) && !store.transaction_accepted({"wide-account-2",0}),"The earlier transactions return to New");
    check(store.transaction_accepted({"later",0}),"The later checking transaction stays accepted");
    store.select_account(1);check(store.account().frozen,"Checking stays frozen");
    store.select_account(2);check(!store.account().frozen,"Savings thaws");
    store.select_account(3);check(!store.account().frozen,"Card thaws");
    store.verify();
}
void held_import_other_account(const std::filesystem::path& directory) {
    auto store=ImportStore::create(directory/"held-other.db","synthetic","Checking",Currency("CAD"),"2026-01-01");
    store.create_account(2,"Savings",Currency("CAD"),"2026-01-01");
    const std::string coffee="D01/02/2026\nT-1\nPCoffee\n^\n";
    store.ingest("base",coffee,qif::DateOrder::dmy);
    store.accept_all("accept",true);
    store.select_account(2);
    store.ingest("other",coffee,qif::DateOrder::dmy);
    const auto row=store.row({"other",0});
    const auto batches=store.batches();
    const auto batch=std::find_if(batches.begin(),batches.end(),[&](const auto& value){return value.id==row.identity.batch;});
    check(batch!=batches.end(),"Missing savings import");
    bool linked=false;
    for(const auto& candidate:row.candidates){
        if(candidate.batch.find("base")==std::string::npos)continue;
        store.decide(row.identity,batch->revision,{imports::Disposition::duplicate,candidate});
        linked=true;break;
    }
    store.select_account(1);
    const auto page=history_page(store,1);
    const auto* base=find_action(page,"base");
    check(base,"The checking import stays on its account");
    if(!linked){check(base->undoable,"Another account's separate import does not block Undo");return;}
    check(!base->undoable && base->undo_wait.find("Switch to Savings")!=std::string::npos && base->undo_wait.find("undo")!=std::string::npos,"The row names the other account when its import is not in this list");
    check(!find_action(page,"other"),"The other account's import is not a row here");
}
void connected_undo(const std::filesystem::path& directory) {
    {
        auto store=ImportStore::create(directory/"separate.db","synthetic","Checking",Currency("CAD"),"2026-01-01");
        store.ingest("four",bank_rows({"A","B","C","D"}),qif::DateOrder::dmy);
        rename_payees(store,"r0",{{"four",0}},"A1");
        rename_payees(store,"r1",{{"four",1}},"B1");
        rename_payees(store,"r2",{{"four",2}},"C1");
        rename_payees(store,"r3",{{"four",3}},"D1");
        const auto preview=store.preview_connected_undo("r0",store.action_token());
        check(preview.lines.size()==1 && preview.lines.front().id=="r0","Separate payee groups undo alone");
        store.observer([&](storage::ImportPhase phase){if(phase==storage::ImportPhase::before_commit)throw std::runtime_error("stop before save");});
        bool stopped=false;try{store.undo_connected("stopSeparate",preview);}catch(const std::runtime_error&){stopped=true;}
        store.observer({});
        check(stopped && payee_of(store,{"four",0})=="A1" && store.action_head()->id=="r3","A refused save leaves every payee applied");
        store.verify();
        store.undo_connected("undoSeparate",store.preview_connected_undo("r0",store.action_token()));
        check(payee_of(store,{"four",0})=="A" && payee_of(store,{"four",1})=="B1" && payee_of(store,{"four",2})=="C1" && payee_of(store,{"four",3})=="D1","Only the chosen payee returns");
        check(store.action_head()->id=="r3" && refuses_latest(store,"r0"),"Older Undo stays off the newest-action command");
        const auto page=history_page(store,1);
        check(find_action(page,"r1") && find_action(page,"r2") && find_action(page,"r3") && !find_action(page,"r0"),"The undone rename leaves the chain");
        undo(store,"undoNewest","r3");
        check(payee_of(store,{"four",3})=="D" && store.action_head()->id=="r2","The newest action still undoes by itself");
        store.verify();
    }
    {
        auto store=ImportStore::create(directory/"chain.db","synthetic","Checking",Currency("CAD"),"2026-01-01");
        store.ingest("src",bank_rows({"A","B","C","D","E"}),qif::DateOrder::dmy);
        edit(store,"c1",{"src",2},"C1");
        rename_payees(store,"abc",{{"src",0},{"src",1},{"src",2}},"Group");
        edit(store,"d1",{"src",3},"D1");
        rename_payees(store,"bc",{{"src",1},{"src",2}},"Later");
        edit(store,"b3",{"src",1},"B3");
        edit(store,"e1",{"src",4},"E1");
        edit(store,"c4",{"src",2},"C4");
        store.correct_opening("open1","2026-01-01",Money(500,Currency("CAD")));
        const auto preview=store.preview_connected_undo("c1",store.action_token());
        std::vector<std::string> ids;for(const auto& line:preview.lines)ids.push_back(line.id);
        check(ids==std::vector<std::string>{"c4","b3","bc","abc","c1"},"Connected Undo lists the shared transactions newest first");
        store.undo_connected("undoChain",preview);
        check(payee_of(store,{"src",0})=="A" && payee_of(store,{"src",1})=="B" && payee_of(store,{"src",2})=="C","Shared payees return to the imported text");
        check(payee_of(store,{"src",3})=="D1" && payee_of(store,{"src",4})=="E1","Unrelated payees stay");
        check(store.action_head()->id=="open1" && store.account().opening.units()==500,"An opening that wrote no transaction stays applied");
        const auto page=history_page(store,1);
        check(find_action(page,"open1") && find_action(page,"e1") && find_action(page,"d1") && find_action(page,"src") && !find_action(page,"c1"),"Unrelated actions remain on the page");
        store.verify();
    }
    {
        auto store=ImportStore::create(directory/"accept.db","synthetic","Checking",Currency("CAD"),"2026-01-01");
        store.ingest("one",source("Pay"),qif::DateOrder::dmy);
        rename_payees(store,"ren",{{"one",0}},"Renamed");
        store.accept_all("accept",true);
        const auto preview=store.preview_connected_undo("ren",store.action_token());
        check(preview.lines.size()==2 && preview.lines[0].id=="accept" && preview.lines[1].id=="ren","Acceptance after a rename is on the list");
        store.undo_connected("undoRenamed",preview);
        check(!store.transaction_accepted({"one",0}) && payee_of(store,{"one",0})=="Pay" && store.action_head()->id=="one","Undo returns the transaction to New and keeps the import");
        store.verify();
    }
    {
        auto store=ImportStore::create(directory/"stale.db","synthetic","Checking",Currency("CAD"),"2026-01-01");
        store.ingest("two",bank_rows({"Keep","Other"}),qif::DateOrder::dmy);
        rename_payees(store,"keep",{{"two",0}},"Kept");
        const auto preview=store.preview_connected_undo("keep",store.action_token());
        edit(store,"other",{"two",1},"Edited");
        bool stale=false;try{store.undo_connected("staleUndo",preview);}catch(const storage::ImportError& error){stale=std::string(error.what()).find("Refresh the action and try again.")!=std::string::npos;}
        check(stale && payee_of(store,{"two",0})=="Kept" && payee_of(store,{"two",1})=="Edited" && store.action_head()->id=="other","A stale Undo writes nothing");
        store.verify();
    }
    {
        auto store=ImportStore::create(directory/"import.db","synthetic","Checking",Currency("CAD"),"2026-01-01");
        store.ingest("src",bank_rows({"Left","Right"}),qif::DateOrder::dmy);
        edit(store,"editLeft",{"src",0},"Changed");
        imports::DraftRow manual{"2026-01-02","Kept manual","",Transaction::manual(Money(-250,Currency("CAD")),{{"","",Money(-250,Currency("CAD"))}})};
        store.create_manual("kept",manual);
        const auto preview=store.preview_connected_undo("src",store.action_token());
        check(preview.lines.size()==2 && preview.lines[0].id=="editLeft" && preview.lines[1].id=="src","An import closure includes its later edit only");
        store.undo_connected("undoSrc",preview);
        check(store.action_head() && store.action_head()->id=="kept" && payee_of(store,{"kept",0})=="Kept manual","The unrelated manual remains");
        bool removed=false;try{const auto row=store.row({"src",0});removed=!row.draft.has_value();}catch(...){removed=true;}
        check(removed,"Undoing the import removes its rows");
        store.verify();
    }
    {
        auto store=ImportStore::create(directory/"layers.db","synthetic","Checking",Currency("CAD"),"2026-01-01");
        store.ingest("src",bank_rows({"A","B","C","D","E","F","G"}),qif::DateOrder::dmy);
        store.accept_all("accept",true);
        std::vector<imports::Occurrence> all;
        for(std::size_t i=0;i<7;++i) all.push_back({"src",i});
        rename_payees(store,"base",all,"First");
        edit(store,"layer1",{"src",0},"Second");
        edit(store,"layer2",{"src",0},"Third");
        const auto preview=store.preview_connected_undo("base",store.action_token());
        std::vector<std::string> ids;for(const auto& line:preview.lines)ids.push_back(line.id);
        check(ids==std::vector<std::string>{"layer2","layer1","base"},"Two later edits of an accepted selection stay on its Undo list");
        store.undo_connected("undoLayers",preview);
        const char* restored[]={"A","B","C","D","E","F","G"};
        for(std::size_t i=0;i<7;++i) check(payee_of(store,{"src",i})==restored[i],"Accepted selection and its later edits return together");
        check(store.action_head() && store.action_head()->id=="accept","Acceptance stays after the selection Undo");
        store.verify();
    }
    {
        auto store=ImportStore::create(directory/"layers-top.db","synthetic","Checking",Currency("CAD"),"2026-01-01");
        store.ingest("src",bank_rows({"A","B","C","D","E","F","G"}),qif::DateOrder::dmy);
        store.accept_all("accept",true);
        edit(store,"older",{"src",0},"Older");
        std::vector<imports::Occurrence> all;
        for(std::size_t i=0;i<7;++i) all.push_back({"src",i});
        rename_payees(store,"newer",all,"Newer");
        const auto preview=store.preview_connected_undo("older",store.action_token());
        check(preview.lines.size()==2 && preview.lines[0].id=="newer" && preview.lines[1].id=="older","A later accepted selection is on the earlier edit's list");
        store.undo_connected("undoOlder",preview);
        const char* restored[]={"A","B","C","D","E","F","G"};
        for(std::size_t i=0;i<7;++i) check(payee_of(store,{"src",i})==restored[i],"Undoing the earlier edit also restores the later selection");
        check(store.action_head() && store.action_head()->id=="accept","Acceptance stays after the layered Undo");
        store.verify();
    }
    {
        auto store=ImportStore::create(directory/"grouped-accept.db","synthetic","Checking",Currency("CAD"),"2026-01-01");
        store.create_account(2,"Savings",Currency("CAD"),"2026-01-01");
        const std::string qif="!Account\nNChecking\nTBank\n^\n!Type:Bank\nD01/01/2026\nT-10.00\nPLeft\n^\n!Account\nNSavings\nTBank\n^\n!Type:Bank\nD01/01/2026\nT-5.00\nPRight\n^\n";
        OperationContext capture,materialize;
        store.prepare_import_group("both",qif,qif::DateOrder::dmy,{{0,1,{}},{1,2,{}}},capture);
        store.resume_import_group("both",materialize);
        store.accept_all("accept",true);
        check(store.current_ledger().size()==1,"Accepted grouped import is in the checking ledger");
        store.select_account(2);
        check(store.current_ledger().size()==1,"Accepted grouped import is in the savings ledger");
        store.select_account(1);
        const auto preview=store.preview_connected_undo("both",store.action_token());
        check(preview.lines.size()==2 && preview.lines[0].id=="accept" && preview.lines[1].id=="both","Accepted grouped import undo includes Accept");
        store.undo_connected("undoGrouped",preview);
        check(store.current_ledger().empty() && !store.action_head(),"Undoing the accepted grouped import removes it");
        store.select_account(2);
        check(store.current_ledger().empty(),"The other account loses the imported rows too");
        store.verify();
    }
}
void link_then_undo_import(const std::filesystem::path& directory) {
    const Currency cad("CAD");
    auto round=[&](ImportStore& store,const char* payment,const char* receipt,const char* coffee,const char* join){
        store.select_account(1);
        store.ingest(payment,std::string("!Type:Bank\nD01/01/2026\nT-100.00\nPPayment\nL[Visa]\n^\n"),qif::DateOrder::dmy);
        store.select_account(2);
        store.ingest(receipt,std::string("!Type:Bank\nD03/01/2026\nT100.00\nPReceipt\nL[Checking]\n^\n"),qif::DateOrder::dmy);
        store.select_account(1);
        store.ingest(coffee,"D05/01/2026\nT-4.00\nPCoffee\n^\n",qif::DateOrder::dmy);
        const auto sheet=store.review_sheet();
        const auto question=std::find_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& value){return value.kind==ReviewKind::link && value.rows.size()>1;});
        check(question!=sheet.questions.end(),"The payment and the receipt are one link question");
        ReviewAnswer link;link.question=question->key;link.generation=sheet.generation;link.action=ReviewAction::link;link.selected={{payment,0},{receipt,0}};
        store.answer_review(join,link);
        const auto page=history_page(store,1);
        const auto* older=find_action(page,payment);
        const auto* later=find_action(page,coffee);
        check(older && older->undoable,"The earlier import keeps Undo beside a later import");
        check(later && later->undoable,"The later import keeps its own Undo");
        const auto preview=store.preview_connected_undo(payment,store.action_token());
        check(preview.refusal.empty(),"Undo of the earlier import can finish");
        bool includesLink=false,includesLater=false;
        for(const auto& line:preview.lines){if(line.id==join)includesLink=true;if(line.id==coffee)includesLater=true;}
        check(includesLink && !includesLater,"The link is undone with the import, and the other import stays");
        store.undo_connected(std::string("undo-")+payment,preview);
        check(store.action_head() && store.action_head()->id==coffee,"The unrelated import remains the newest action");
        store.verify();
    };
    auto store=ImportStore::create(directory/"link-undo.db","synthetic","Checking",cad,"2026-01-01");
    store.opening(0,"2026-01-01",Money(0,cad));
    store.create_account(2,"Visa",cad,"2026-01-01");
    store.select_account(2);store.opening(0,"2026-01-01",Money(0,cad));
    round(store,"out","in","later","join");
    undo(store,"undoLater","later");
    store.select_account(1);
    store.ingest("out2","!Type:Bank\nD01/01/2026\nT-100.00\nPPayment\nL[Visa]\n^\n",qif::DateOrder::dmy);
    store.select_account(2);
    store.ingest("in2","!Type:Bank\nD03/01/2026\nT100.00\nPReceipt\nL[Checking]\n^\n",qif::DateOrder::dmy);
    const auto again=store.review_sheet();
    const auto second=std::find_if(again.questions.begin(),again.questions.end(),[](const auto& value){return value.kind==ReviewKind::link && value.rows.size()>1;});
    check(second!=again.questions.end(),"The reimported payment is a link question");
    ReviewAnswer relink;relink.question=second->key;relink.generation=again.generation;relink.action=ReviewAction::link;relink.selected={{"out2",0},{"in2",0}};
    store.answer_review("rejoin",relink);
    undo(store,"undoRejoin","rejoin");
    const auto afterLink=store.preview_connected_undo("out2",store.action_token());
    check(afterLink.refusal.empty(),"Undo of the import can finish after the link was undone");
    store.undo_connected("undoOut2",afterLink);
    store.verify();
    const auto receipt=store.preview_connected_undo("in2",store.action_token());
    check(receipt.refusal.empty(),"Undo of the receipt import can finish after its link was restored");
    store.undo_connected("undoIn2",receipt);
    store.verify();
}
bool shows_generated(ImportStore& store) {
    for(const auto& row:store.current_ledger())if(row.identity.batch.starts_with("~transfer-"))return true;
    return false;
}
void merge_and_link_history(const std::filesystem::path& path) {
    const Currency cad("CAD");
    auto store=ImportStore::create(path,"synthetic","Checking",cad,"2026-01-01");
    store.create_account(2,"Savings",cad,"2026-01-01");
    store.ingest("left","!Type:Bank\nD01/01/2026\nT-10.00\nPAlpha\n^\n",qif::DateOrder::dmy);
    store.select_account(2);
    store.ingest("right","!Type:Bank\nD02/01/2026\nT10.00\nPBeta\n^\n",qif::DateOrder::dmy);
    auto fact=[&](std::int64_t account,const char* batch) {
        store.select_account(account);
        const auto row=store.row({batch,0});
        const auto& allocation=row.draft->transaction.allocations().front();
        const bool imported=row.draft->transaction.original_imported_amount().has_value();
        std::int64_t revision=0;for(const auto& item:store.batches())if(item.id==batch)revision=item.revision;
        transfers::AllocationFact value{{account,{batch,0},allocation.identity},allocation.amount,row.draft->date,transfers::State::draft,imported,false,!imported};
        return std::pair{value,revision};
    };
    const auto [left,left_revision]=fact(1,"left");
    const auto [right,right_revision]=fact(2,"right");
    store.select_account(1);
    TransferRequest link{};link.action=TransferAction::merge;link.link="pair";link.kept="pair-kept";link.expected_sequence=store.transfer_sequence();
    link.left=left;link.right=right;link.batch_revision=left_revision;link.right_revision=right_revision;link.payee="Alpha";
    store.apply_transfer("link-pair",link);store.verify();
    store.ingest("later",source("Gamma"),qif::DateOrder::dmy);
    edit(store,"later-edit",{"later",0},"Gamma edited");
    const auto checking=history_page(store,1);
    const auto* linked=find_action(checking,"link-pair");
    check(linked && linked->label=="Link" && linked->undoable,"A manual link is a Link row after a later edit");
    bool saw_alpha=false,saw_beta=false;
    for(const auto& member:linked->members){if(member.payee=="Alpha" && member.state=="New")saw_alpha=true;if(member.payee=="Beta" && member.state=="New")saw_beta=true;}
    check(saw_alpha && saw_beta,"Link names both transactions");
    check(find_action(history_page(store,2),"link-pair"),"Link appears on the other account");
    const auto link_preview=store.preview_connected_undo("link-pair",store.action_token());
    check(link_preview.refusal.empty() && link_preview.label=="Link","Link undo can finish");
    bool undoes_edit=false;for(const auto& line:link_preview.lines)if(line.id=="later-edit")undoes_edit=true;
    check(!undoes_edit,"An unrelated later edit stays when the link is undone");
    store.undo_connected("undo-link",link_preview);store.verify();
    check(store.action_head() && store.action_head()->id=="later-edit","The later edit remains newest");
    auto active_link=[&](std::int64_t account,const char* batch){store.select_account(account);for(const auto& value:store.transfers()){if(value.link.unresolved || value.link.origin.state==transfers::State::removed || value.link.destination.state==transfers::State::removed)continue;for(const auto* side:{&value.link.origin,&value.link.destination})if(side->endpoint.entry==imports::Occurrence{batch,0})return true;}return false;};
    check(!active_link(1,"left") && !active_link(2,"right"),"Undo removes the link");
    store.select_account(1);check(store.row({"left",0}).draft->payee=="Alpha","The first transaction stays");
    store.select_account(2);check(store.row({"right",0}).draft->payee=="Beta","The other transaction stays");store.select_account(1);

    store.ingest("twins","!Type:Bank\nD03/01/2026\nT-4.00\nPRed\n^\nD03/01/2026\nT-4.00\nPBlue\n^\n",qif::DateOrder::dmy);
    ReviewAnswer merge;merge.question="selected";merge.action=ReviewAction::merge;merge.generation=store.review_sheet().generation;merge.selected={{"twins",0},{"twins",1}};merge.survivor={"twins",0};
    store.answer_review("merge-two",merge);store.verify();
    edit(store,"after-merge",{"later",0},"After merge");
    const auto merged=history_page(store,1);
    const auto* kept=find_action(merged,"merge-two");
    check(kept && kept->label=="Merge" && kept->undoable,"A keep-one merge stays on Change history");
    bool saw_red=false,saw_blue=false;
    for(const auto& member:kept->members){if(member.payee=="Red" && member.state=="New")saw_red=true;if(member.payee=="Blue" && member.state=="Removed" && !member.in_ledger)saw_blue=true;}
    check(saw_red && saw_blue,"Merge names the transaction that stayed and the one that left");
    const auto merge_preview=store.preview_connected_undo("merge-two",store.action_token());
    check(merge_preview.refusal.empty() && merge_preview.label=="Merge","Merge undo can finish");
    store.undo_connected("undo-merge",merge_preview);store.verify();
    check(store.row({"twins",0}).decision.disposition==imports::Disposition::include && store.row({"twins",1}).decision.disposition==imports::Disposition::include,"Undo puts both transactions back");
    check(store.action_head() && store.action_head()->id=="after-merge","The later edit remains after undoing the merge");

    store.ingest("out","!Type:Bank\nD04/01/2026\nT-25.00\nPPayment\nL[Savings]\n^\n",qif::DateOrder::dmy);
    store.select_account(2);
    store.ingest("in","!Type:Bank\nD05/01/2026\nT25.00\nPReceipt\nL[Checking]\n^\n",qif::DateOrder::dmy);
    check(shows_generated(store),"The payment is shown twice before it is merged");
    const auto sheet=store.review_sheet();
    const auto question=std::find_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& value){return value.kind==ReviewKind::link && value.rows.size()>1;});
    check(question!=sheet.questions.end(),"The payment and the receipt are one link question");
    ReviewAnswer join;join.question=question->key;join.generation=sheet.generation;join.action=ReviewAction::link;join.selected={question->rows.front().identity,question->rows[1].identity};
    store.answer_review("join-payment",join);store.verify();
    check(!shows_generated(store),"Same-payment merge removes the extra entry");
    store.select_account(1);
    edit(store,"after-join",{"later",0},"After join");
    const auto joined=history_page(store,1);
    const auto* payment=find_action(joined,"join-payment");
    check(payment && payment->label=="Merge" && payment->undoable,"A same-payment merge is a Merge row");
    bool saw_payment=false,saw_receipt=false,saw_removed=false;
    for(const auto& member:payment->members){if(member.payee=="Payment")saw_payment=true;if(member.payee=="Receipt")saw_receipt=true;if(member.state=="Removed")saw_removed=true;}
    check(saw_payment && saw_receipt && saw_removed,"Same-payment merge names both transactions and the extra entry that left");
    check(find_action(history_page(store,2),"join-payment"),"Same-payment merge appears on the other account");
    const auto join_preview=store.preview_connected_undo("join-payment",store.action_token());
    check(join_preview.refusal.empty() && join_preview.label=="Merge","Same-payment merge undo can finish");
    store.undo_connected("undo-join",join_preview);store.verify();
    check(shows_generated(store),"Undo brings the extra entry back");
    check(store.action_head() && store.action_head()->id=="after-join","The later edit remains after undoing the merge");
    store.certify({});
}
bool on_ledger(ImportStore& store,const char* batch,std::size_t ordinal) {
    for(const auto& row:store.current_ledger())if(row.identity.batch==batch && row.identity.ordinal==ordinal)return true;
    return false;
}
void unmerge_kept(const std::filesystem::path& path) {
    const Currency cad("CAD");
    {auto store=ImportStore::create(path,"synthetic","Checking",cad,"2026-01-01");
    store.ingest("plain",source("Ordinary"),qif::DateOrder::dmy);
    check(!store.can_unmerge({{"plain",0}}),"An ordinary transaction cannot be unmerged");
    store.ingest("twins","!Type:Bank\nD03/01/2026\nT-4.00\nPRed\n^\nD03/01/2026\nT-4.00\nPBlue\n^\n",qif::DateOrder::dmy);
    ReviewAnswer merge;merge.question="selected";merge.action=ReviewAction::merge;merge.generation=store.review_sheet().generation;merge.selected={{"twins",0},{"twins",1}};merge.survivor={"twins",0};
    store.answer_review("merge-one",merge);store.verify();
    edit(store,"keep-edit",{"twins",0},"Red edited");
    check(store.can_unmerge({{"twins",0}}),"The kept row of one merge can be unmerged");
    check(!store.can_unmerge({{"twins",0},{"plain",0}}),"Unmerge stays unavailable when another transaction is selected");
    store.unmerge("unmerge-one",{{"twins",0}});store.verify();
    const auto retry_token=store.action_token();
    check(store.unmerge("unmerge-one",{{"twins",0}}).operation=="unmerge-one" && store.action_token()==retry_token,"Keep-one Unmerge retry returns its receipt without another mutation");
    bool changed_retry=false;try{store.unmerge("unmerge-one",{{"plain",0}});}catch(const storage::ImportError&){changed_retry=true;}
    check(changed_retry && store.action_token()==retry_token,"Unmerge rejects changed retry selections");
    check(on_ledger(store,"twins",0) && on_ledger(store,"twins",1),"Unmerge puts the hidden transaction back");
    check(store.row({"twins",0}).draft->payee=="Red edited","A later edit of the kept transaction stays");
    check(store.row({"twins",1}).draft->payee=="Blue" && store.row({"twins",1}).decision.disposition==imports::Disposition::include,"The transaction that left returns as it was");
    check(!store.can_unmerge({{"twins",0}}),"Unmerge is finished");
    const auto page=history_page(store,1);
    const auto* row=find_action(page,"unmerge-one");
    check(row && row->label=="Unmerge" && row->undoable,"Unmerge is its own Change history row");
    check(!find_action(page,"merge-one"),"The merge row leaves Change history once it is unmerged");
    undo(store,"undo-unmerge","unmerge-one");
    check(!on_ledger(store,"twins",1) && store.row({"twins",0}).draft->payee=="Red edited","Undo of Unmerge hides that transaction again and keeps the later edit");
    check(store.can_unmerge({{"twins",0}}),"The kept row can be unmerged again");
    store.ingest("third","!Type:Bank\nD04/01/2026\nT-4.00\nPGreen\n^\n",qif::DateOrder::dmy);
    ReviewAnswer again;again.question="selected";again.action=ReviewAction::merge;again.generation=store.review_sheet().generation;again.selected={{"twins",0},{"third",0}};again.survivor={"twins",0};
    store.answer_review("merge-two",again);store.verify();
    check(!store.can_unmerge({{"twins",0}}),"Two merges of the same kept row cannot be split by one Unmerge");
    store.certify({});}
    {auto reopened=ImportStore::open(path,"synthetic");
     check(reopened.can_unmerge({{"twins",0}})==false,"Two merges stay joined after the file is closed");
     reopened.verify();}
    {auto fresh=ImportStore::create(std::filesystem::path(path.string()+"-closed"),"synthetic","Checking",cad,"2026-01-01");
    fresh.ingest("twins","!Type:Bank\nD03/01/2026\nT-4.00\nPRed\n^\nD03/01/2026\nT-4.00\nPBlue\n^\n",qif::DateOrder::dmy);
    ReviewAnswer closed;closed.question="selected";closed.action=ReviewAction::merge;closed.generation=fresh.review_sheet().generation;closed.selected={{"twins",0},{"twins",1}};closed.survivor={"twins",0};
    fresh.answer_review("merge-closed",closed);edit(fresh,"later",{"twins",0},"Red kept");fresh.certify({});}
    {auto reopened=ImportStore::open(std::filesystem::path(path.string()+"-closed"),"synthetic");
     check(!reopened.action_head() && reopened.can_unmerge({{"twins",0}}),"Unmerge remains after Change history is cleared");
     reopened.unmerge("unmerge-closed",{{"twins",0}});reopened.verify();
     check(on_ledger(reopened,"twins",1) && reopened.row({"twins",0}).draft->payee=="Red kept","Unmerge after close restores the hidden transaction and keeps the later edit");}
    {
        const auto accepted_file=path.string()+"-accepted";
        auto store=ImportStore::create(accepted_file,"synthetic","Checking",cad,"2026-01-01");
        const std::string evidence="!Type:Bank\nD03/01/2026\nT-4.00\nPRed\n^\nD03/01/2026\nT-4.00\nPBlue\n^\n";
        store.ingest("twins",evidence,qif::DateOrder::dmy);
        const imports::Occurrence kept{"twins",0},hidden{"twins",1};
        ReviewAnswer merge;
        merge.question="selected";merge.action=ReviewAction::merge;
        merge.generation=store.review_sheet().generation;
        merge.selected={kept,hidden};merge.survivor=kept;
        store.answer_review("merge-accepted",merge);
        store.accept_all("accept");
        if(!store.rules_supported()){
            bool explained=false;
            try {store.unmerge("unmerge-accepted",{kept});}
            catch(const storage::ImportError& error){
                explained=std::string_view(error.what()).find("Undo Accept transactions")!=std::string_view::npos;
            }
            check(explained && !on_ledger(store,"twins",1),"Rules-off gives the accepted import refusal");
            return;
        }
        edit(store,"edit-kept",kept,"Kept edit");
        test_session::close_reopen(store,accepted_file,"synthetic");
        check(store.can_unmerge({kept}),"Accepted merge is available after close");
        const auto confirmed=store.committed_entry(kept);
        const auto before=store.action_token();
        const auto check_joined=[&]{
            check(!on_ledger(store,"twins",1) && store.committed_balance()==Money(-400,cad) &&
                  store.balance()==Money(-400,cad),"Joined posting contributes only once");
        };
        const auto check_restored=[&]{
            check(store.transaction_accepted(kept) && !store.transaction_accepted(hidden) && on_ledger(store,"twins",1),
                  "Only the restored posting is New");
            check(store.committed_entry(kept).token.revision==confirmed.token.revision &&
                  store.committed_entry(kept).current.draft.payee=="Kept edit","Unmerge preserves the accepted posting and edits");
            const auto original=store.row(hidden);
            check(original.restored_draft && original.source.payee=="Blue" && original.source.original_amount==Money(-400,cad) &&
                  original.draft->payee=="Blue" && store.imported_original(hidden)==hidden &&
                  store.evidence("twins")==evidence,"Restored row retains its original bank evidence and values");
            check(store.committed_balance()==Money(-400,cad) && store.balance()==Money(-800,cad) &&
                  store.projected_balance()==Money(-800,cad),"Only the New balance includes the restored posting");
        };
        store.observer([](storage::ImportPhase phase){
            if(phase==storage::ImportPhase::before_commit)throw std::runtime_error("Interrupted Unmerge");
        });
        bool interrupted=false;
        try{store.unmerge("unmerge-accepted",{kept});}catch(const std::runtime_error&){interrupted=true;}
        store.observer({});
        check(interrupted && store.action_token()==before && !store.review_outcome("unmerge-accepted"),"Interrupted Unmerge leaves no receipt or Undo step");
        check_joined();store.verify();
        store.observer([](storage::ImportPhase phase){
            if(phase==storage::ImportPhase::after_commit)throw std::runtime_error("Lost Unmerge acknowledgement");
        });
        interrupted=false;
        try{store.unmerge("unmerge-accepted",{kept});}catch(const std::runtime_error&){interrupted=true;}
        store.observer({});
        check(interrupted && store.review_outcome("unmerge-accepted").has_value(),"Unmerge receipt survives a lost acknowledgement");
        check_restored();store.verify();
        const auto history=history_page(store,1,hidden);
        const auto* restoration=find_action(history,"unmerge-accepted");
        check(restoration && restoration->members.size()==1 && restoration->members.front().in_ledger &&
              restoration->members.front().state=="New" && restoration->balance.change.units==-400,
              "Change history shows the restored posting and its balance change");
        const auto token=store.action_token();
        store.unmerge("unmerge-accepted",{kept});
        check(token==store.action_token(),"Unmerge retry creates no extra action");
        undo(store,"undo-unmerge-accepted","unmerge-accepted");check_joined();
        store.redo_action("redo-unmerge",redo_preview(store));check_restored();
        check(store.accept_all("accept-restored").transactions==1 && store.transaction_accepted(hidden) &&
              store.committed_balance()==Money(-800,cad),"Accept publishes only the restored posting");
        undo(store,"undo-restored-accept","accept-restored");check_restored();
        test_session::close_reopen(store,accepted_file,"synthetic");
        check_restored();store.verify();
        store.ingest("reimport",evidence,qif::DateOrder::dmy);
        check(store.import_result("reimport").already_present==2,"Reimport recognizes both original occurrences");
        store.verify();
        test_session::close_reopen(store,accepted_file,"synthetic");
        const auto removal=store.rollback_review();
        check(removal.transactions==1,"Discard counts the restored New posting");
        store.rollback_account("discard-restored",removal.token);
        check_joined();
        check(store.transaction_accepted(kept) && store.evidence("twins")==evidence,"Discard preserves acceptance and bank evidence");
        store.verify();
    }
}
void unmerge_linked(const std::filesystem::path& path) {
    const Currency cad("CAD");
    auto active=[&](ImportStore& store,std::int64_t account,const char* batch){store.select_account(account);for(const auto& value:store.transfers()){if(value.link.unresolved || value.link.origin.state==transfers::State::removed || value.link.destination.state==transfers::State::removed)continue;for(const auto* side:{&value.link.origin,&value.link.destination})if(side->endpoint.entry==imports::Occurrence{batch,0} && (side->independent_evidence || side->ledger_entry))return true;}return false;};
    auto fact=[&](ImportStore& store,std::int64_t account,const char* batch) {
        store.select_account(account);
        const auto row=store.row({batch,0});
        const auto& allocation=row.draft->transaction.allocations().front();
        const bool imported=row.draft->transaction.original_imported_amount().has_value();
        std::int64_t revision=0;for(const auto& item:store.batches())if(item.id==batch)revision=item.revision;
        transfers::AllocationFact value{{account,{batch,0},allocation.identity},allocation.amount,row.draft->date,transfers::State::draft,imported,false,!imported};
        return std::pair{value,revision};
    };
    {
        auto store=ImportStore::create(path,"synthetic","Checking",cad,"2026-01-01");
        store.create_account(2,"Savings",cad,"2026-01-01");
        store.ingest("left","!Type:Bank\nD01/01/2026\nT-10.00\nPAlpha\n^\n",qif::DateOrder::dmy);
        store.select_account(2);
        store.ingest("right","!Type:Bank\nD02/01/2026\nT10.00\nPBeta\n^\n",qif::DateOrder::dmy);
        const auto [left,left_revision]=fact(store,1,"left");
        const auto [right,right_revision]=fact(store,2,"right");
        store.select_account(1);
        TransferRequest link{};link.action=TransferAction::merge;link.link="pair";link.kept="pair-kept";link.expected_sequence=store.transfer_sequence();
        link.left=left;link.right=right;link.batch_revision=left_revision;link.right_revision=right_revision;link.payee="Alpha";
        store.apply_transfer("link-pair",link);store.verify();
        store.ingest("later",source("Gamma"),qif::DateOrder::dmy);
        edit(store,"later-edit",{"later",0},"Gamma edited");
        check(store.can_unmerge({{"left",0}}),"One linked transaction can be unmerged");
        check(store.unmerge_notice({{"left",0}}).find("Both transactions stay")!=std::string::npos,"A link that left both transactions says both stay");
        check(!store.can_unmerge({{"left",0},{"right",0}}),"Unmerge stays unavailable when another transaction is selected");
        store.unmerge("unmerge-link",{{"left",0}});store.verify();
        check(!active(store,1,"left") && !active(store,2,"right"),"Unmerge separates the link");
        store.select_account(1);check(store.row({"left",0}).draft->payee=="Alpha" && store.row({"later",0}).draft->payee=="Gamma edited","The linked transaction and a later edit stay");
        store.select_account(2);check(store.row({"right",0}).draft->payee=="Beta","The other transaction stays");
        store.select_account(1);
        const auto page=history_page(store,1);
        const auto* row=find_action(page,"unmerge-link");
        check(row && row->label=="Unmerge" && row->undoable,"Unmerge of a link is its own Change history row");
        check(!find_action(page,"link-pair"),"The link row leaves Change history once it is unmerged");
        undo(store,"undo-unmerge-link","unmerge-link");
        check(active(store,1,"left") && active(store,2,"right"),"Undo of Unmerge puts the link back");
        store.select_account(1);check(store.row({"later",0}).draft->payee=="Gamma edited","Undo of Unmerge keeps the later edit");
        store.certify({});
    }
    {auto reopened=ImportStore::open(path,"synthetic");
     check(!reopened.action_head() && reopened.can_unmerge({{"left",0}}),"Unmerge of a link remains after Change history is cleared");
     reopened.unmerge("unmerge-closed-link",{{"left",0}});reopened.verify();
     check(!active(reopened,1,"left") && !active(reopened,2,"right"),"Unmerge after close separates the link");
     reopened.select_account(1);check(on_ledger(reopened,"left",0),"The first transaction stays after close");
     reopened.select_account(2);check(on_ledger(reopened,"right",0),"The other transaction stays after close");}
    const auto payment=std::filesystem::path(path.string()+"-payment");
    {
        auto store=ImportStore::create(payment,"synthetic","Checking",cad,"2026-01-01");
        store.create_account(2,"Savings",cad,"2026-01-01");
        store.ingest("out","!Type:Bank\nD04/01/2026\nT-25.00\nPPayment\nL[Savings]\n^\n",qif::DateOrder::dmy);
        store.select_account(2);
        store.ingest("in","!Type:Bank\nD05/01/2026\nT25.00\nPReceipt\nL[Checking]\n^\n",qif::DateOrder::dmy);
        check(shows_generated(store),"The payment is shown twice before it is merged");
        const auto sheet=store.review_sheet();
        const auto question=std::find_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& value){return value.kind==ReviewKind::link && value.rows.size()>1;});
        check(question!=sheet.questions.end(),"The payment and the receipt are one link question");
        ReviewAnswer join;join.question=question->key;join.generation=sheet.generation;join.action=ReviewAction::link;join.selected={question->rows.front().identity,question->rows[1].identity};
        store.answer_review("join-payment",join);store.verify();
        check(!shows_generated(store),"Same-payment merge removes the extra entry");
        store.select_account(2);
        check(store.can_unmerge({{"in",0}}),"The account that showed two rows can unmerge the one that remains");
        check(store.unmerge_notice({{"in",0}}).find("this account")!=std::string::npos,"Unmerge says the extra entry comes back in this account");
        const auto before=store.current_ledger().size();
        store.unmerge("unmerge-payment",{{"in",0}});store.verify();
        store.select_account(2);
        check(shows_generated(store) && store.current_ledger().size()>before,"Unmerge puts the extra entry back beside the bank transaction");
        const auto reopened_sheet=store.review_sheet();
        check(std::count_if(reopened_sheet.questions.begin(),reopened_sheet.questions.end(),[](const auto& value){return value.kind==ReviewKind::link && value.rows.size()>1;})==1,"Unmerge puts the payment back on Review");
        store.select_account(1);undo(store,"undo-unmerge-payment","unmerge-payment");store.select_account(2);check(!shows_generated(store),"Undo of Unmerge removes the extra entry again");
        const auto joined_sheet=store.review_sheet();
        check(std::none_of(joined_sheet.questions.begin(),joined_sheet.questions.end(),[](const auto& value){return value.kind==ReviewKind::link && value.rows.size()>1;}),"Undo of Unmerge leaves the payment joined");
        store.certify({});
    }
    {auto reopened=ImportStore::open(payment,"synthetic");
     check(reopened.can_unmerge({{"out",0}}),"Unmerge of a payment remains after the file is closed");
     reopened.unmerge("unmerge-closed-payment",{{"out",0}});reopened.verify();
     reopened.select_account(2);check(shows_generated(reopened),"Unmerge after close puts the extra entry back");
     const auto sheet=reopened.review_sheet();
     const auto question=std::find_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& value){return value.kind==ReviewKind::link && value.rows.size()>1;});
     check(question!=sheet.questions.end(),"Unmerge after close puts the payment back on Review");
     ReviewAnswer refuse;refuse.question=question->key;refuse.generation=sheet.generation;refuse.action=ReviewAction::not_linked;
     reopened.answer_review("not-payment",refuse);reopened.verify();
     const auto refused=reopened.review_sheet();
     check(std::none_of(refused.questions.begin(),refused.questions.end(),[](const auto& value){return value.kind==ReviewKind::link && value.rows.size()>1;}),"Not this transfer keeps the split payment off Review");
     reopened.select_account(2);check(shows_generated(reopened),"Not this transfer leaves the extra entry");}
    auto count=[&](ImportStore& store,std::int64_t account){store.select_account(account);return store.current_ledger().size();};
    const auto both=std::filesystem::path(path.string()+"-both");
    std::size_t savings_before=0,visa_before=0,savings_merged=0,visa_merged=0;
    auto visa_payment=[&](ImportStore& store){
        const auto sheet=store.review_sheet();
        bool paired=false,one_sided=false;
        for(const auto& question:sheet.questions){
            if(question.kind!=ReviewKind::link)continue;
            bool savings=false,visa=false;
            for(const auto& row:question.rows){if(row.account==2 && row.draft.payee=="Visa payment")savings=true;if(row.account==3 && row.draft.payee=="Payment from Savings")visa=true;}
            if(savings && visa && question.rows.size()>=2)paired=true;
            if(question.rows.size()==1 && !question.waiting_link.empty() && (savings||visa))one_sided=true;
        }
        return std::pair{paired,one_sided};
    };
    {
        auto store=ImportStore::create(both,"synthetic","Checking",cad,"2026-01-01");
        store.create_account(2,"Savings",cad,"2026-01-01");
        store.create_account(3,"Visa",cad,"2026-01-01");
        store.ingest("checking","!Type:Bank\nD15/10/2026\nT-800.00\nPTransfer to Savings\nL[Savings]\n^\nD15/10/2026\nT-450.00\nPVisa payment\nL[Visa]\n^\n",qif::DateOrder::dmy);
        store.select_account(2);
        store.ingest("savings","!Type:Bank\nD15/10/2026\nT800.00\nPTransfer from Checking\nL[Checking]\n^\nD15/10/2026\nT-200.00\nPVisa payment\nL[Visa]\n^\n",qif::DateOrder::dmy);
        store.select_account(3);
        store.ingest("visa","!Type:CCard\nD15/10/2026\nT450.00\nPPayment from Checking\nL[Checking]\n^\nD15/10/2026\nT200.00\nPPayment from Savings\nL[Savings]\n^\n",qif::DateOrder::dmy);
        savings_before=count(store,2);visa_before=count(store,3);
        const auto sheet=store.review_sheet();
        const app::ReviewQuestion* payment=nullptr;
        for(const auto& question:sheet.questions){
            if(question.kind!=ReviewKind::link || question.rows.size()<2)continue;
            bool savings=false,visa=false;
            for(const auto& row:question.rows){if(row.account==2)savings=true;if(row.account==3)visa=true;}
            if(savings && visa)payment=&question;
        }
        check(payment!=nullptr,"The savings and visa payments are one link");
        ReviewAnswer join;join.question=payment->key;join.generation=sheet.generation;join.action=ReviewAction::link;join.selected={payment->rows[0].identity,payment->rows[1].identity};
        store.answer_review("join-visa",join);store.verify();
        savings_merged=count(store,2);visa_merged=count(store,3);
        check(savings_merged<savings_before && visa_merged<visa_before,"Merging the visa payment removes a row from savings and from visa");
        store.select_account(3);
        imports::Occurrence kept{"",0};bool found=false;
        for(const auto& row:store.current_ledger())if(row.draft.payee=="Payment from Savings"){kept=row.identity;found=true;}
        check(found && store.can_unmerge({kept}),"The merged visa payment can be unmerged");
        check(store.unmerge_notice({kept}).find("Savings")!=std::string::npos,"Unmerge says the savings row comes back");
        store.unmerge("unmerge-visa",{kept});store.verify();
        check(count(store,2)==savings_before && count(store,3)==visa_before,"Unmerge puts the removed rows back in savings and visa");
        const auto split=visa_payment(store);
        check(split.first && !split.second,"Unmerge shows both lines of the payment on Review");
        undo(store,"undo-unmerge-visa","unmerge-visa");
        check(count(store,2)==savings_merged && count(store,3)==visa_merged,"Undo of Unmerge removes those rows again");
        const auto joined=visa_payment(store);check(!joined.first && !joined.second,"Undo of Unmerge leaves that payment joined");
        store.certify({});
    }
    {auto reopened=ImportStore::open(both,"synthetic");
     reopened.select_account(3);
     imports::Occurrence kept{"",0};bool found=false;
     for(const auto& row:reopened.current_ledger())if(row.draft.payee=="Payment from Savings"){kept=row.identity;found=true;}
     check(found && reopened.can_unmerge({kept}),"Unmerge of a payment in both accounts remains after the file is closed");
     reopened.unmerge("unmerge-closed-visa",{kept});reopened.verify();
     check(count(reopened,2)==savings_before && count(reopened,3)==visa_before,"Unmerge after close puts the removed rows back in savings and visa");
     const auto split=visa_payment(reopened);check(split.first && !split.second,"Unmerge after close shows both lines on Review");
     const auto sheet=reopened.review_sheet();
     const app::ReviewQuestion* payment=nullptr;
     for(const auto& question:sheet.questions){
         if(question.kind!=ReviewKind::link || question.rows.size()<2)continue;
         bool savings=false,visa=false;
         for(const auto& row:question.rows){if(row.account==2 && row.draft.payee=="Visa payment")savings=true;if(row.account==3 && row.draft.payee=="Payment from Savings")visa=true;}
         if(savings && visa)payment=&question;
     }
     check(payment!=nullptr,"The reopened payment can be linked again");
     ReviewAnswer again;again.question=payment->key;again.generation=sheet.generation;again.action=ReviewAction::link;again.selected={payment->rows[0].identity,payment->rows[1].identity};
     reopened.answer_review("join-visa-again",again);reopened.verify();
     check(count(reopened,2)==savings_merged && count(reopened,3)==visa_merged,"Linking the reopened payment removes the extra rows again");
     const auto joined=visa_payment(reopened);check(!joined.first && !joined.second,"The payment leaves Review once it is linked again");}
    {
        auto store=ImportStore::create(std::filesystem::path(path.string()+"-accepted"),"synthetic","Checking",cad,"2026-01-01");
        store.create_account(2,"Savings",cad,"2026-01-01");
        store.ingest("out","!Type:Bank\nD04/01/2026\nT-25.00\nPPayment\nL[Savings]\n^\n",qif::DateOrder::dmy);
        store.select_account(2);
        store.ingest("in","!Type:Bank\nD05/01/2026\nT25.00\nPReceipt\nL[Checking]\n^\n",qif::DateOrder::dmy);
        const auto sheet=store.review_sheet();
        const auto question=std::find_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& value){return value.kind==ReviewKind::link && value.rows.size()>1;});
        check(question!=sheet.questions.end(),"Accepted-payment fixture has a link question");
        ReviewAnswer join;join.question=question->key;join.generation=sheet.generation;join.action=ReviewAction::link;join.selected={question->rows.front().identity,question->rows[1].identity};
        store.answer_review("join-accepted",join);store.accept_all("accept-payment",true);store.verify();
        store.select_account(2);
        check(store.transaction_accepted({"in",0}) && store.can_unmerge({{"in",0}}),"An accepted payment can still be unmerged");
        check(store.unmerge_notice({{"in",0}}).find("stay accepted")!=std::string::npos,"Unmerge says the accepted payments stay accepted");
        const auto before=store.current_ledger().size();
        store.unmerge("unmerge-accepted",{{"in",0}});store.verify();
        const auto retry_token=store.action_token();
        check(store.unmerge("unmerge-accepted",{{"in",0}}).operation=="unmerge-accepted" && store.action_token()==retry_token,"Accepted-link Unmerge retry is idempotent");
        bool changed=false;try{store.unmerge("unmerge-accepted",{{"out",0}});}catch(const storage::ImportError&){changed=true;}
        check(changed && store.action_token()==retry_token,"Link Unmerge binds retries to the original selection");
        check(store.transaction_accepted({"in",0}),"Unmerge leaves the accepted receipt accepted");
        store.select_account(1);check(store.transaction_accepted({"out",0}),"Unmerge leaves the accepted payment accepted");
        store.select_account(2);
        bool extra=false;for(const auto& row:store.current_ledger())if(row.identity.batch.starts_with("~transfer-")){extra=true;check(!row.committed,"The extra entry comes back and is not accepted");}
        check(extra && store.current_ledger().size()>before,"Unmerge after Accept puts the extra entry back");
        const auto opened=store.review_sheet();
        check(std::count_if(opened.questions.begin(),opened.questions.end(),[](const auto& value){return value.kind==ReviewKind::link && value.rows.size()>1;})==1,"Review shows both lines of the accepted payment");
        undo(store,"undo-unmerge-accepted","unmerge-accepted");
        store.select_account(2);check(!shows_generated(store) && store.transaction_accepted({"in",0}),"Undo of that Unmerge removes the extra entry and leaves the receipt accepted");
        for(const auto* batch:{"out","in"}){
            store.select_account(std::string_view(batch)=="out"?1:2);
            const imports::Occurrence id{batch,0};
            auto entry=store.committed_entry(id);auto corrected=entry.current.draft;corrected.date="2026-01-10";
            std::int64_t revision=0;for(const auto& info:store.batches())if(info.id==batch)revision=info.revision;
            store.edit_transaction(std::string("correct-date-")+batch,id,revision,entry.token,corrected);store.verify();
            const auto before=store.action_token();const auto balance=store.balance();
            for(const auto* selected:{"out","in"}){
                const auto preview=store.preview_unmerge({{selected,0}});
                check(!preview.available && preview.notice.empty(),"Date correction blocks Unmerge from either account");
                bool refused=false;try{store.unmerge("refused-unmerge",{{selected,0}});}catch(const storage::ImportError&){refused=true;}
                check(refused && store.action_token()==before && store.balance()==balance,"Refused Unmerge changes neither history nor money");
            }
            check(store.committed_entry(id).current.draft.date=="2026-01-10","Refused Unmerge preserves the corrected date");store.verify();
            undo(store,std::string("undo-date-")+batch,std::string("correct-date-")+batch);
            check(store.preview_unmerge({id}).available,"Undo of the date correction restores Unmerge availability");
        }
        store.certify({});
    }
}
void unmerge_faults(const std::filesystem::path& directory) {
    fault_vfs::install();const auto seed=directory/"unmerge-seed.db";
    {
        auto store=ImportStore::create(seed,"synthetic","Checking",Currency("CAD"),"2026-01-01");
        store.create_account(2,"Savings",Currency("CAD"),"2026-01-01");
        store.ingest("out","!Type:Bank\nD04/01/2026\nT-25.00\nPPayment\nL[Savings]\n^\n",qif::DateOrder::dmy);
        store.select_account(2);store.ingest("in","!Type:Bank\nD05/01/2026\nT25.00\nPReceipt\nL[Checking]\n^\n",qif::DateOrder::dmy);
        const auto sheet=store.review_sheet();
        const auto q=std::find_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& v){return v.kind==ReviewKind::link && v.rows.size()>1;});
        check(q!=sheet.questions.end(),"Fault fixture has a transfer pair");
        ReviewAnswer answer;answer.question=q->key;answer.generation=sheet.generation;answer.action=ReviewAction::link;answer.selected={q->rows[0].identity,q->rows[1].identity};
        store.answer_review("join",answer);store.accept_all("accept",true);store.certify({});
    }
    fault_vfs::sweep_both(1000, [&](bool crash, int boundary) {
        const auto file=directory/(std::string(crash?"unmerge-crash-":"unmerge-io-")+std::to_string(boundary));
        std::filesystem::copy_file(seed,file);bool fired=false;
        if(crash){
            const auto child=fork();check(child>=0,"fork failed");
            if(child==0){try{auto store=ImportStore::open(file,"synthetic");fault_vfs::arm(boundary,SQLITE_IOERR_WRITE,true,true);store.unmerge("split",{{"out",0}});_exit(0);}catch(...){_exit(72);}}
            int status=0;check(waitpid(child,&status,0)==child,"wait failed");check(WIFEXITED(status) && (WEXITSTATUS(status)==0 || WEXITSTATUS(status)==71),"Unexpected Unmerge crash result");fired=WEXITSTATUS(status)==71;
        }else{
            auto store=ImportStore::open(file,"synthetic");fault_vfs::arm(boundary,boundary%2?SQLITE_FULL:SQLITE_IOERR_WRITE);
            try{store.unmerge("split",{{"out",0}});}catch(const std::exception&){if(!fault_vfs::fired)throw;}
            fired=fault_vfs::fired;fault_vfs::disarm();
        }
        {
            auto recovered=ImportStore::open(file,"synthetic");recovered.verify();const bool saved=recovered.review_outcome("split").has_value();
            for(const auto account:{1,2}){
                recovered.select_account(account);int extras=0;
                for(const auto& row:recovered.current_ledger())if(row.identity.batch.starts_with("~transfer-")){++extras;check(!row.committed,"Restored extras stay unaccepted");}
                check(extras==(saved?1:0),"Both account projections agree with durable Unmerge receipt");
            }
            check(recovered.transaction_accepted({"out",0}) && recovered.transaction_accepted({"in",0}),"Failure preserves acceptance");
            recovered.unmerge("split",{{"out",0}});recovered.verify();
            const auto token=recovered.action_token();recovered.unmerge("split",{{"out",0}});check(recovered.action_token()==token,"Recovered retry does not mutate");
            recovered.certify({});
        }
        std::filesystem::remove(file);
        return fired;
    });
}
void corrupt_lineage(const std::filesystem::path& directory) {
    int serial=0;
    for(const auto* sql:{"UPDATE review_undo_members SET consumed=0", "UPDATE review_undo_members SET original_child='missing'"}) {
        const auto path=directory/("corrupt-"+std::to_string(++serial));
        {auto store=ImportStore::create(path,"synthetic","Checking",Currency("CAD"),"2026-01-01");store.ingest("first",source("Original"),qif::DateOrder::dmy);edit(store,"A",{"first",0},"A");edit(store,"B",{"first",0},"B");undo(store,"undoB","B");}
        sqlite3* db=nullptr;check(sqlite3_open(path.c_str(),&db)==SQLITE_OK,"Open synthetic corruption fixture");check(sqlite3_key(db,"synthetic",9)==SQLITE_OK,"Unlock synthetic fixture");
        check(sqlite3_exec(db,"DROP TRIGGER review_undo_members_immutable",nullptr,nullptr,nullptr)==SQLITE_OK,"Drop fixture trigger");check(sqlite3_exec(db,sql,nullptr,nullptr,nullptr)==SQLITE_OK,"Alter synthetic lineage");check(sqlite3_close(db)==SQLITE_OK,"Close fixture");
        bool rejected=false;try{auto store=ImportStore::open(path,"synthetic");store.verify();}catch(const storage::ImportError&){rejected=true;}check(rejected,"Forged restoration lineage must fail recovery");
    }
}

}
int main(int argc,char** argv){
    auto path=(std::filesystem::temp_directory_path()/"ispentit-action-repository-XXXXXX").string();
    if(!mkdtemp(path.data()))return 2;
    struct Cleanup{std::string path;~Cleanup(){std::filesystem::remove_all(path);}} cleanup{path};
    cycle_redo=std::getenv("ISPENTIT_TEST_REDO") || (argc>1 && std::string_view(argv[1])=="redo");
    try {
        if(argc>1 && std::string_view(argv[1])=="import_transfer_undo"){
            import_transfer_undo_cases(path);return 0;
        }
        if(argc>1 && std::string_view(argv[1])=="destination_first_undo"){
            undo_destination_first_group(std::filesystem::path(path)/"destination-first.db");return 0;
        }
        if(argc>1 && std::string_view(argv[1])=="close_after_group_undo"){
            close_after_grouped_acceptance_undo(std::filesystem::path(path)/"close-group-undo.db");return 0;
        }
        if(argc>1 && std::string_view(argv[1])=="unmerge"){
            unmerge_kept(std::filesystem::path(path)/"unmerge.db");std::cout<<"Unmerge passed\n";return 0;
        }
        linear_stack(path);redo_dependencies(path);if(argc>1 && std::string_view(argv[1])=="redo_faults"){redo_faults(path);return 0;}if(argc>1 && std::string_view(argv[1])=="unmerge_faults"){unmerge_faults(path);return 0;}if(argc>1 && std::string_view(argv[1])=="composed_faults"){composed_faults(path);return 0;}if(argc>1 && std::string_view(argv[1])=="faults"){acceptance_faults(path);return 0;}if(argc>1 && std::string_view(argv[1])=="held_import"){held_import_undo(path);older_acceptance_undo(path);older_acceptance_undo_many_accounts(path);held_import_other_account(path);std::cout<<"Held import Undo passed\n";return 0;}if(argc>1 && std::string_view(argv[1])=="link_undo"){link_then_undo_import(path);std::cout<<"Link import Undo passed\n";return 0;}if(argc>1 && std::string_view(argv[1])=="merge_history"){merge_and_link_history(std::filesystem::path(path)/"merge-history.db");std::cout<<"Merge history passed\n";return 0;}if(argc>1 && std::string_view(argv[1])=="unmerge_link"){unmerge_linked(std::filesystem::path(path)/"unmerge-link.db");std::cout<<"Unmerge link passed\n";return 0;}corrupt_lineage(path);link_then_undo_import(path);merge_and_link_history(std::filesystem::path(path)/"merge-history.db");unmerge_kept(std::filesystem::path(path)/"unmerge.db");unmerge_linked(std::filesystem::path(path)/"unmerge-link.db");held_import_undo(path);older_acceptance_undo(path);older_acceptance_undo_many_accounts(path);held_import_other_account(path);grouped_import(std::filesystem::path(path)/"grouped.db");relationships(std::filesystem::path(path)/"relationships.db");currencies(std::filesystem::path(path)/"currencies.db");repair(std::filesystem::path(path)/"repair.db");composed_rules(std::filesystem::path(path)/"rules.db");run(std::filesystem::path(path)/"synthetic.db");committed(std::filesystem::path(path)/"committed.db");pending_acceptance(std::filesystem::path(path)/"pending.db");acceptance_decisions(std::filesystem::path(path)/"decisions.db");change_history(std::filesystem::path(path)/"history.db");connected_undo(path);
        {auto reopened=ImportStore::open(std::filesystem::path(path)/"committed.db","synthetic");reopened.verify();check(reopened.batches().empty() && !reopened.action_head(),"Retired import is collected at close");}
        std::cout<<"Repository action tests passed\n";}
    catch(const storage::ImportError& error){std::cerr<<error.what()<<" code="<<error.code()<<'\n';return 1;}
    catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
