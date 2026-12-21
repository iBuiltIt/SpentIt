#include <ispentit/diagnostics.hpp>
#include <cstdlib>
#include <ispentit/import_store.hpp>
#include "fault_vfs.hpp"
#include "session_test_helpers.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <source_location>
#include <cerrno>
#include <chrono>
#include <sys/wait.h>
using namespace ispentit;
using namespace ispentit::storage;
namespace fs=std::filesystem;
namespace {
constexpr auto password="synthetic-account-password";
const Currency cad("CAD"),jpy("JPY");
const std::string input="D1/1/2026\nT-10\nPPRIVATE-SYNTHETIC-ACCOUNTS\n^\n";
struct Directory {
    fs::path path;
    Directory(){auto s=(fs::temp_directory_path()/"ispentit-accounts-XXXXXX").string();auto* p=mkdtemp(s.data());if(!p)throw std::runtime_error("Temporary directory failed");path=fs::canonical(p);}
    ~Directory(){std::error_code error;fs::remove_all(path,error);}
};
void check(bool value,const std::source_location where=std::source_location::current()){if(!value)throw std::runtime_error("Account assertion failed at line "+std::to_string(where.line()));}
template<class F> void rejected(F f,const std::source_location where=std::source_location::current()){bool failed=false;try{f();}catch(const ImportError&){failed=true;}check(failed,where);}
ImportStore create(const fs::path& path){return ImportStore::create(path,password,"Checking",cad,"2026-01-01");}
void setup(const fs::path& path){auto s=create(path);s.opening(0,"2026-01-01",Money(10000,cad));s.ingest("checking",input,qif::DateOrder::dmy);s.commit("checking",0,"checking-commit");s.create_account(2,"Japan",jpy,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(500,jpy));s.ingest("japan",input,qif::DateOrder::dmy);}
// Initial category decisions are explicit import work, before ordinary commands.
void choose_import_categories(ImportStore& s,std::string_view source) {
    for(const auto& choice:s.missing_import_categories())if(choice.source==source){
        app::OperationContext context;s.resolve_import_categories(source,choice.names,context);return;
    }
}
std::int64_t revision(ImportStore& s,std::string_view id){for(const auto& b:s.batches())if(b.id==id)return b.revision;throw std::runtime_error("Missing account fixture batch");}
void no_leaks(const fs::path& dir){for(const auto& entry:fs::directory_iterator(dir))if(entry.is_regular_file()){std::ifstream f(entry.path(),std::ios::binary);std::string bytes{std::istreambuf_iterator<char>(f),{}};check(bytes.find(password)==bytes.npos && bytes.find("PRIVATE-SYNTHETIC-ACCOUNTS")==bytes.npos && bytes.find("GROUP-FAULT-MARKER")==bytes.npos && !bytes.starts_with("SQLite format 3"));}}
void exact_record_evidence(ImportStore& store,std::string_view batch){
    const auto parsed=store.parsed_source(batch);const auto bytes=store.evidence(batch);
    for(std::size_t i=0;i<parsed.records.size();++i){const auto& r=parsed.records[i];check(store.record_evidence({std::string(batch),i})==bytes.substr(r.begin,r.end-r.begin));}
    bool missing=false;try{store.record_evidence({std::string(batch),parsed.records.size()});}catch(const std::exception&){missing=true;}check(missing);
}
void group_benchmark() {
    Directory d;auto store=create(d.path/"benchmark");
    std::string bytes="!Account\nNSynthetic\nTBank\n^\n!Type:Bank\n";
    for(std::size_t i=0;i<19436;++i) {
        bytes+="D2026-01-01\nT-10.38\nPSynthetic\n";
        bytes+=(i==294 || i==570 || i==571 || i==893)?"SSynthetic\n":"LSynthetic\n";
        bytes+="Cc\n^\n";
    }
    auto start=std::chrono::steady_clock::now();
    const auto timing=[&](const char* phase){const auto now=std::chrono::steady_clock::now();std::cout<<phase<<" ms: "<<std::chrono::duration<double,std::milli>(now-start).count()<<std::endl;start=now;};
    app::OperationContext capture;
    store.prepare_import_group("benchmark",bytes,qif::DateOrder::dmy,{{0,2,app::AccountCreation{2,"Synthetic",cad,"2026-01-01"},false}},capture);
    timing("Capture and initial group status");
    app::OperationContext resume;
    const auto group=store.resume_import_group("benchmark",resume);
    timing("Materialize and returned group status");
    check(group.blocked_records==4 && group.unresolved>=4);
    check(store.import_groups().at(0).blocked_records==4);
    timing("Reload group status");
    store.select_account(2);check(store.committed_balance()==Money(0,cad));
    store.abort_import_group("benchmark");
    timing("Abort");
}
void group_snapshot_invalidation() {
    Directory d;auto s=create(d.path/"snapshots");
    app::OperationContext capture;
    s.prepare_import_group("snapshot","!Type:Bank\nD2026-01-02\nT-10\nLGeneral\n^\n",qif::DateOrder::dmy,{{0,2,app::AccountCreation{2,"Snapshot",cad,"2026-01-01"},false}},capture);
    app::OperationContext resume;s.resume_import_group("snapshot",resume);choose_import_categories(s,"snapshot");s.select_account(2);
    const imports::Occurrence id{"snapshot-account-0",0};
    const auto snapshot=[&]{return s.import_groups().at(0);};
    check(snapshot().accounts[0].reviewed_change==Money(-1000,cad));
    s.select_account(1);check(snapshot().accounts[0].reviewed_change==Money(-1000,cad));s.select_account(2);
    auto edit=*s.row(id).draft;
    auto first=edit.transaction.allocations();first[0].amount=Money(-1100,cad);
    edit.transaction=edit.transaction.corrected(Money(-1100,cad),first);
    s.save(id,revision(s,id.batch),edit);
    check(snapshot().unresolved_transfers==0 && snapshot().accounts[0].reviewed_change==Money(-1100,cad));
    auto next=*s.row(id).draft;auto allocations=next.transaction.allocations();allocations[0].category="General";allocations[0].amount=Money(-1200,cad);
    next.transaction=next.transaction.corrected(Money(-1200,cad),allocations);
    s.observer([](ImportPhase phase){if(phase==ImportPhase::before_commit)throw ImportError(SQLITE_IOERR,"Synthetic pre-commit failure");});
    rejected([&]{s.save(id,revision(s,id.batch),next);});s.observer({});
    check(snapshot().unresolved_transfers==0 && snapshot().accounts[0].reviewed_change==Money(-1100,cad));
    s.save(id,revision(s,id.batch),next);
    check(snapshot().unresolved_transfers==0 && snapshot().accounts[0].reviewed_change==Money(-1200,cad));

    app::LedgerSelectionEdit deletion;
    deletion.action=app::LedgerSelectionAction::remove;
    deletion.account=2;
    deletion.generation=s.ledger_edit_generation();
    deletion.selected={id};
    app::OperationContext remove;
    s.edit_transactions("snapshot-delete",deletion,remove);
    check(s.row(id).excluded_by_clear && s.current_ledger().empty() && s.acceptance_review().transactions==0);
    s.undo_transaction_edit("undo-snapshot-delete","snapshot-delete");
    check(!s.row(id).excluded_by_clear && s.current_ledger().size()==1 && s.acceptance_review().transactions==1);
    check(snapshot().unresolved==0);
    s.commit(id.batch,revision(s,id.batch),"snapshot-commit");check(snapshot().state==app::GroupState::started);
    s.verify();
}
void groups(){
    Directory d;const auto path=d.path/"group";
    const std::string bytes="!Option:AutoSwitch\n!Account\nNFirst synthetic\nTBank\nB25\n^\n!Type:Bank\nD1/1/2026\nTbad\nLFood/Class\n^\n!Account\nNSecond synthetic\nTCCard\nB-10\n^\n!Type:CCard\nD2/1/2026\nT-10\n^\n";
    const std::vector<app::ImportAccountMapping> mapping{{0,2,app::AccountCreation{2,"First synthetic",cad,"2026-01-01"},false},{1,3,app::AccountCreation{3,"Second synthetic",cad,"2026-01-01"},false}};
    {
        auto s=create(path);app::OperationContext capture;auto group=s.prepare_import_group("group",bytes,qif::DateOrder::dmy,mapping,capture);
        check(group.state==app::GroupState::captured && group.repairs_total==1 && group.repairs_done==0 && s.accounts().size()==3);s.verify();
        auto changed=mapping;changed[0].creation->date="2026-01-02";app::OperationContext retry;rejected([&]{s.prepare_import_group("group",bytes,qif::DateOrder::dmy,changed,retry);});
        app::OperationContext cancelled;cancelled.request();bool was_cancelled=false;try{s.resume_import_group("group",cancelled);}catch(const app::OperationCancelled&){was_cancelled=true;}check(was_cancelled && s.import_groups()[0].state==app::GroupState::captured);
    }
    {
        auto s=ImportStore::open(path,password);check(s.startup_import_cleanup() && s.accounts().size()==1);app::OperationContext capture;check(s.import_group_outcome("group")->state==app::GroupState::aborted);s.prepare_import_group("group-retry",bytes,qif::DateOrder::dmy,mapping,capture);app::OperationContext resume;auto group=s.resume_import_group("group-retry",resume);choose_import_categories(s,"group-retry");check(group.state==app::GroupState::reviewing);s.verify();
        s.select_account(3);
        rejected([&]{s.commit("group-retry-account-1",revision(s,"group-retry-account-1"),"too-soon");});check(s.committed_balance()==Money(0,cad));
        s.select_account(2);check(s.evidence("group-retry-account-0")==bytes);rejected([&]{s.opening(0,"2026-01-01",Money(25,cad));});
        exact_record_evidence(s,"group-retry-account-0");rejected([&]{s.record_evidence({"group-retry-account-1",0});});
        app::RowView row=s.row({"group-retry-account-0",0});check(row.source.repairable && !row.source.original_amount);
        imports::DraftRow repair{"2026-01-01","","",Transaction::repaired_import({},Money(2500,cad),{{"Food","",Money(2500,cad)}})};
        s.save(row.identity,revision(s,row.identity.batch),repair);exact_record_evidence(s,"group-retry-account-0");s.decide(row.identity,revision(s,row.identity.batch),{imports::Disposition::include,{}});
        group=s.import_groups()[0];check(group.repairs_done==1 && group.repairs_total==1);
        check(s.account().opening.units()==0 && s.account().opening_confirmed);
        check(s.import_groups()[0].unresolved==0);check(s.commit("group-retry-account-0",revision(s,"group-retry-account-0"),"first-commit").after==Money(2500,cad));
        rejected([&]{s.abort_import_group("group-retry");});s.select_account(3);
        check(s.import_groups()[0].unresolved==0);check(s.commit("group-retry-account-1",revision(s,"group-retry-account-1"),"second-commit").after==Money(-1000,cad));s.verify();
        exact_record_evidence(s,"group-retry-account-1");s.backup_to(d.path/"backup",password);
    }
    {auto restored=ImportStore::open(d.path/"backup",password);check(restored.import_groups()[0].state==app::GroupState::started);restored.select_account(2);exact_record_evidence(restored,"group-retry-account-0");restored.select_account(3);exact_record_evidence(restored,"group-retry-account-1");restored.verify();}
    {
        auto s=ImportStore::open(path,password);auto aborted=mapping;auto abort_bytes=bytes;
        abort_bytes.replace(abort_bytes.find("First synthetic"),15,"Abort first synthetic");abort_bytes.replace(abort_bytes.find("Second synthetic"),16,"Abort second synthetic");
        aborted[0].creation->name="Abort first synthetic";aborted[1].creation->name="Abort second synthetic";aborted[0].account=4;aborted[0].creation->identity=4;aborted[1].account=5;aborted[1].creation->identity=5;
        app::OperationContext capture;s.prepare_import_group("abort",abort_bytes,qif::DateOrder::dmy,aborted,capture);app::OperationContext resume;s.resume_import_group("abort",resume);choose_import_categories(s,"abort");
        s.select_account(4);imports::DraftRow repair{"2026-01-01","","",Transaction::repaired_import({},Money(2500,cad),{{"Food","",Money(2500,cad)}})};s.save({"abort-account-0",0},revision(s,"abort-account-0"),repair);
        test_session::close_reopen(s,path,password);s.abort_import_group("abort");check(s.account().identity==4);s.abort_import_group("abort");check(s.accounts().size()==5 && s.next_account_identity()==6);
        s.select_account(4);check(s.balance()==Money(0,cad));rejected([&]{s.create_account(4,"First synthetic",cad,"2026-01-01");});
        app::OperationContext retry;bool terminal=false;try{s.prepare_import_group("abort",abort_bytes,qif::DateOrder::dmy,aborted,retry);}catch(const app::OperationAlreadyCompleted&){terminal=true;}check(terminal);check(s.import_group_outcome("abort")->state==app::GroupState::aborted);s.verify();
    }
    {auto s=ImportStore::open(path,password);check(s.accounts().size()==5 && s.import_groups().size()==1);s.verify();}no_leaks(d.path);
}
void account_aliases_test() {
    for(bool repair:{false,true}) {
        Directory d;const auto path=d.path/"aliases";
        const std::string bytes="!Type:Cat\nNBank Export A\nE\n^\nNFees\nE\n^\n!Account\nNBank Export A\nTBank\n^\n!Type:Bank\nD2026-02-02\nT800\nL[Bank Export B]\n^\n!Account\nNBank Export B\nTBank\n^\n!Type:Bank\nD"+std::string(repair?"2026-02-03":"2026-02-02")+"\nT-802.25\nSbank export a\n$-800\nSFees\n$-2.25\n^\n";
        {auto s=create(path);s.create_account(2,"Original wallet",cad,"2026-01-01");s.create_account(3,"Original savings",cad,"2026-01-01");
         for(auto id:{2,3}){s.select_account(id);s.opening(0,"2026-01-01",Money(0,cad));}
         s.select_account(2);s.rename_account("rename-wallet","My wallet");
         app::OperationContext capture;s.prepare_import_group("aliases",bytes,qif::DateOrder::dmy,{{0,2,{}},{1,3,{}}},capture);
         check(s.resolve_account_name("Original wallet")==2 && s.resolve_account_name("bank export a")==2 && s.account().name=="My wallet");
         rejected([&]{s.create_account(4,"BANK EXPORT A",cad,"2026-01-01");});
         rejected([&]{s.rename_account("collision","Original savings");});
         rejected([&]{s.apply_category_change("collision-category",{app::CategoryAction::create,"alias-category","Bank Export A",{},CategoryKind::leaf},0);});
         app::OperationContext resume;s.resume_import_group("aliases",resume);choose_import_categories(s,"aliases");
         check(s.transfers().size()==(repair?2:1));
         if(repair){
             const auto sheet=s.review_sheet();const auto question=std::find_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& q){return q.kind==app::ReviewKind::link && q.rows.size()>1;});check(question!=sheet.questions.end());
             app::ReviewAnswer link;link.question=question->key;link.generation=sheet.generation;link.action=app::ReviewAction::link;link.selected={{"aliases-account-0",0},{"aliases-account-1",0}};link.left_allocation="source-0";link.right_allocation="source-0";s.answer_review("link-delayed",link);
         }
         s.verify();}
        {auto s=ImportStore::open(path,password);check(s.resolve_account_name("Original wallet")==2 && s.resolve_account_name("BANK EXPORT A")==2);
         app::OperationContext resolve;s.resolve_import_transfers("aliases",resolve);s.select_account(2);check(s.import_groups()[0].unresolved_transfers==0);
         exact_record_evidence(s,"aliases-account-0");s.commit("aliases-account-0",revision(s,"aliases-account-0"),"wallet-commit");
         check(s.category_catalog().categories.size()==1 && s.category_catalog().categories[0].name=="Fees");
         s.select_account(3);exact_record_evidence(s,"aliases-account-1");check(s.evidence("aliases-account-1")==bytes);s.commit("aliases-account-1",revision(s,"aliases-account-1"),"savings-commit");check(s.committed_balance()==Money(-80225,cad));s.verify();s.backup_to(d.path/"backup",password);}
        {auto s=ImportStore::open(d.path/"backup",password);check(s.resolve_account_name("Bank Export A")==2);s.select_account(2);check(s.account().name=="My wallet" && s.committed_balance()==Money(80000,cad));s.verify();}
    }
}
void mapped_transfers() {
    const auto source=[](std::string first,std::string second){return "!Account\nNExport A\nTBank\n^\n!Type:Bank\n"+first+"!Account\nNExport B\nTBank\n^\n!Type:Bank\n"+second;};
    const std::string left="D2026-01-02\nT-12\nETransfer memo\nS[Export B]\n$-10\nSFees\n$-2\n^\n";
    const std::string right="D2026-01-02\nT10\nL[Export A]\n^\n";
    for(bool destination_first:{false,true}) for(int count:{1,3}) {
        std::string ls,rs;for(int n=0;n<count;++n){ls+=left;rs+=right;}
        Directory d;const auto path=d.path/"mapped";
        {auto s=create(path);s.create_account(2,"Different target A",cad,"2026-01-01");s.create_account(3,"Different target B",cad,"2026-01-01");
         for(auto account:{2,3}){s.select_account(account);s.opening(0,"2026-01-01",Money(0,cad));}
         app::OperationContext capture;s.prepare_import_group("mapped",source(ls,rs),qif::DateOrder::dmy,{{0,2,{}},{1,3,{}}},capture);
         app::OperationContext resume;const auto group=s.resume_import_group("mapped",resume);choose_import_categories(s,"mapped");
         check(group.unresolved==0 && group.unresolved_transfers==0 && s.transfers().size()==static_cast<std::size_t>(count));
         s.select_account(2);exact_record_evidence(s,"mapped-account-0");check(s.evidence("mapped-account-0")==source(ls,rs));
         s.select_account(3);exact_record_evidence(s,"mapped-account-1");
         const auto sequence=s.transfer_sequence();app::OperationContext retry;s.resolve_import_transfers("mapped",retry);check(s.transfer_sequence()==sequence);
         s.select_account(2);check(s.projected_balance()==Money(-1200*count,cad) && s.committed_balance()==Money(0,cad));
         s.select_account(3);check(s.projected_balance()==Money(1000*count,cad) && s.committed_balance()==Money(0,cad));
         s.select_account(destination_first?3:2);s.commit(destination_first?"mapped-account-1":"mapped-account-0",revision(s,destination_first?"mapped-account-1":"mapped-account-0"),"first");
         s.select_account(destination_first?2:3);check(s.committed_balance()==Money(0,cad));s.commit(destination_first?"mapped-account-0":"mapped-account-1",revision(s,destination_first?"mapped-account-0":"mapped-account-1"),"second");
         s.verify();s.backup_to(d.path/"backup",password);}
        for(const auto& file:{path,d.path/"backup"}){auto s=ImportStore::open(file,password);s.select_account(2);check(s.committed_balance()==Money(-1200*count,cad) && s.ledger(false).size()==static_cast<std::size_t>(count));s.select_account(3);check(s.committed_balance()==Money(1000*count,cad) && s.ledger(false).size()==static_cast<std::size_t>(count));s.verify();}
    }
    // Cancelling after a generated link was staged rolls back every generated
    // child/history row, retaining only the earlier durable capture for retry.
    {Directory d;auto s=create(d.path/"cancel-generated");app::OperationContext capture;
     s.prepare_import_group("cancel-generated",source(left+left,right),qif::DateOrder::dmy,{{0,2,app::AccountCreation{2,"Export A",cad,"2026-01-01"},false},{1,3,app::AccountCreation{3,"Export B",cad,"2026-01-01"},false}},capture);
     app::OperationContext cancel;cancel.progress=[&](std::string_view phase){if(phase=="Generated transfer staged")cancel.request();};bool stopped=false;
     try{s.resume_import_group("cancel-generated",cancel);}catch(const app::OperationCancelled&){stopped=true;}
     s.select_account(2);check(stopped && s.transfers().empty() && s.import_groups()[0].state==app::GroupState::captured);s.verify();
     app::OperationContext retry;s.resume_import_group("cancel-generated",retry);choose_import_categories(s,"cancel-generated");check(s.transfers().size()==3);s.verify();s.abort_import_group("cancel-generated");s.verify();}
    // Ambiguous groups retain every imported occurrence and generate every explicit counterpart.
    {Directory d;auto s=create(d.path/"ambiguous");app::OperationContext capture;s.prepare_import_group("ambiguous",source(left+left,right+right+right),qif::DateOrder::dmy,{{0,2,app::AccountCreation{2,"Export A",cad,"2026-01-01"},false},{1,3,app::AccountCreation{3,"Export B",cad,"2026-01-01"},false}},capture);app::OperationContext resume;auto group=s.resume_import_group("ambiguous",resume);choose_import_categories(s,"ambiguous");s.select_account(2);check(s.transfers().size()==5 && group.unresolved_transfers==0);
     const auto sheet=s.review_sheet();check(sheet.questions.size()==2);
     for(const auto& question:sheet.questions){
         check(question.kind==app::ReviewKind::link && question.account==2 && !question.waiting_link.empty() && question.rows.size()==4);
         for(std::size_t i=1;i<question.rows.size();++i)check(question.rows[i].account==3 && question.rows[i].identity.ordinal==i-1);
     }
     s.select_account(2);check(s.balance()==Money(-5400,cad));s.select_account(3);check(s.balance()==Money(5000,cad));const auto sequence=s.transfer_sequence();app::OperationContext retry;s.resolve_import_transfers("ambiguous",retry);check(s.transfer_sequence()==sequence);s.abort_import_group("ambiguous");s.verify();}
    {Directory d;auto s=create(d.path/"linked-candidate");app::OperationContext capture;s.prepare_import_group("linked",source(left+left,right),qif::DateOrder::dmy,{{0,2,app::AccountCreation{2,"Export A",cad,"2026-01-01"},false},{1,3,app::AccountCreation{3,"Export B",cad,"2026-01-01"},false}},capture);app::OperationContext resume;s.resume_import_group("linked",resume);choose_import_categories(s,"linked");s.select_account(2);
     const auto sheet=s.review_sheet();const auto q=std::find_if(sheet.questions.begin(),sheet.questions.end(),[](const auto& q){return q.kind==app::ReviewKind::link && q.rows.size()>1;});check(q!=sheet.questions.end());app::ReviewAnswer request;request.question=q->key;request.generation=sheet.generation;request.action=app::ReviewAction::link;request.selected={q->rows[0].identity,q->rows[1].identity};request.left_allocation="source-0";request.right_allocation="source-0";s.answer_review("chosen-operation",request);
     app::OperationContext remaining;s.resolve_import_transfers("linked",remaining);s.select_account(2);check(s.balance()==Money(-2400,cad));s.select_account(3);check(s.balance()==Money(2000,cad));const auto after=s.review_sheet();check(std::count_if(after.questions.begin(),after.questions.end(),[](const auto& q){return !q.waiting_link.empty();})==1);test_session::close_reopen(s,d.path/"linked-candidate",password);s.abort_import_group("linked");s.verify();}
    // Invalid destinations remain correction tasks. Valid explicit destinations
    // generate counterparts even with differing dates or unmatched amounts.
    for(int variant=0;variant<6;++variant) {
        Directory d;auto s=create(d.path/"unresolved");auto l=left,r=right;
        if(variant==0)r.clear();
        if(variant==1)l.replace(l.find("[Export B]"),10,"[Missing]");
        if(variant==2)l.replace(l.find("[Export B]"),10,"[Export A]");
        if(variant==5)r.replace(r.find("T10"),3,"T11");
        if(variant==3)r.replace(r.find("2026-01-02"),10,"2026-01-03");
        app::OperationContext capture;s.prepare_import_group("unresolved",source(l,r),qif::DateOrder::dmy,{{0,2,app::AccountCreation{2,"Export A",cad,"2026-01-01"},false},{1,3,app::AccountCreation{3,"Export B",variant==4?jpy:cad,"2026-01-01"},false}},capture);
        app::OperationContext resume;const auto group=s.resume_import_group("unresolved",resume);choose_import_categories(s,"unresolved");s.select_account(2);const std::size_t generated[]={1,1,1,2,0,2};check(s.transfers().size()==generated[variant]);
        const std::string expected[]={"No reciprocal draft", "absent from", "own account", "different date", "different currency", "exact opposite amount"};
        if(variant==1 || variant==2 || variant==4)check(group.blockers[0].reason.find(expected[variant])!=std::string::npos);else check(group.unresolved_transfers==0);
        s.select_account(2);check(s.committed_balance()==Money(0,cad));s.abort_import_group("unresolved");s.verify();
    }
    {Directory d;auto s=create(d.path/"cancel");
     app::OperationContext capture;s.prepare_import_group("cancel",source(left+left,right+right),qif::DateOrder::dmy,{{0,2,app::AccountCreation{2,"Export A",cad,"2026-01-01"},false},{1,3,app::AccountCreation{3,"Export B",cad,"2026-01-01"},false}},capture);
     app::OperationContext cancelled;cancelled.progress=[&](std::string_view phase){if(phase=="Mapped transfer pair staged")cancelled.request();};bool stopped=false;try{s.resume_import_group("cancel",cancelled);}catch(const app::OperationCancelled&){stopped=true;}s.select_account(2);check(stopped && s.transfers().empty() && s.import_groups()[0].state==app::GroupState::captured);s.verify();app::OperationContext retry;s.resume_import_group("cancel",retry);choose_import_categories(s,"cancel");check(s.transfers().size()==2);s.abort_import_group("cancel");s.verify();}

    // Resolution after a repair uses current amounts and is restart-safe.
    {Directory d;
const auto path=d.path/"repair";
auto s=create(path);
auto bad=right;
bad.replace(bad.find("T10"),3,"Tbad");
app::OperationContext capture;
s.prepare_import_group("repair",source(left+left,bad+right),qif::DateOrder::dmy,{{0,2,app::AccountCreation{2,"Export A",cad,"2026-01-01"},false},{1,3,app::AccountCreation{3,"Export B",cad,"2026-01-01"},false}},capture);
app::OperationContext resume;
s.resume_import_group("repair",resume);choose_import_categories(s,"repair");s.select_account(2);
check(s.transfers().size()==3);
s.select_account(3);
imports::DraftRow edit{"2026-01-02","","",Transaction::repaired_import({},Money(1000,cad),{{"[Export A]","",Money(1000,cad),{},"source-0",0}})};
s.save({"repair-account-1",0},1,edit);
app::OperationContext pending_review;s.resolve_import_transfers("repair",pending_review);
check(s.transfers().size()==3); // Unincluded repaired record must not generate money.
s.decide({"repair-account-1",0},2,{imports::Disposition::include,{}});
app::OperationContext cancel;cancel.request();bool cancelled=false;
try{s.resolve_import_transfers("repair",cancel);}catch(const app::OperationCancelled&){cancelled=true;}
check(cancelled && s.transfers().size()==3);


app::OperationContext resolve;s.resolve_import_transfers("repair",resolve);
check(s.transfers().size()==4);
check(s.import_groups()[0].unresolved_transfers==0);
const auto linked_sequence=s.transfer_sequence();app::OperationContext again;s.resolve_import_transfers("repair",again);
check(s.transfer_sequence()==linked_sequence);
s.verify();
test_session::close_reopen(s,path,password);s.abort_import_group("repair");
check(s.accounts().size()==3);
s.verify();
}
}
void mapping_openings() {
    const std::string bytes="!Account\nNNew account\nTBank\nB100.00\n^\n!Type:Bank\nD2010-01-01\nT-10\nPValid\n^\nD2009-01-01\nTbad\nPRepair\n^\n";
    for(bool reported:{false,true}){
        Directory d;const auto path=d.path/"opening";const std::vector<app::ImportAccountMapping> mappings{{0,2,app::AccountCreation{2,"New account",cad,"2009-01-01"},reported}};
        {auto s=create(path);app::OperationContext capture;s.prepare_import_group("opening",bytes,qif::DateOrder::dmy,mappings,capture);s.select_account(2);check(s.account().opening==Money(reported?10000:0,cad) && s.account().opening_confirmed);s.verify();
         auto changed=mappings;changed[0].use_reported_opening=!reported;app::OperationContext retry;rejected([&]{s.prepare_import_group("opening",bytes,qif::DateOrder::dmy,changed,retry);});}
        {auto s=ImportStore::open(path,password);check(s.startup_import_cleanup() && s.accounts().size()==1);app::OperationContext capture;s.prepare_import_group("opening-retry",bytes,qif::DateOrder::dmy,mappings,capture);app::OperationContext resume;s.resume_import_group("opening-retry",resume);s.select_account(2);check(s.import_groups()[0].accounts[0].balance_choice==(reported?app::ReportedBalanceChoice::fixed_reported:app::ReportedBalanceChoice::fixed_zero));
         imports::DraftRow repair{"2009-01-01","Repair","",Transaction::repaired_import({},Money(2000,cad),{{"","",Money(2000,cad)}})};s.save({"opening-retry-account-0",1},1,repair);s.decide({"opening-retry-account-0",1},2,{imports::Disposition::include,{}});check(s.import_groups()[0].unresolved==0);s.accept_all("accept");check(s.balance()==Money(reported?11000:1000,cad));s.verify();s.backup_to(d.path/"backup",password);}
        {auto s=ImportStore::open(d.path/"backup",password);s.select_account(2);check(s.account().opening==Money(reported?10000:0,cad));s.verify();}
    }
    {Directory d;auto s=create(d.path/"invalid");auto bad=bytes;bad.replace(bad.find("B100.00"),7,"Binvalid");app::OperationContext capture;bool invalid=false;try{s.prepare_import_group("invalid",bad,qif::DateOrder::dmy,{{0,2,app::AccountCreation{2,"New account",cad,"1900-01-01"},true}},capture);}catch(const std::exception&){invalid=true;}check(invalid);check(s.accounts().size()==1 && !s.import_group_outcome("invalid"));s.verify();}
}
// Reopening an unfinished capture leaves a terminal receipt. A new attempt
// must use a fresh command identity, while a completed attempt is retryable.
std::string capture_attempt(ImportStore& store, std::string_view base) {
    for(unsigned attempt=0;;++attempt) {
        const auto id=attempt?std::string(base)+"-retry-"+std::to_string(attempt):std::string(base);
        const auto outcome=store.import_group_outcome(id);
        if(!outcome || outcome->state!=app::GroupState::aborted)return id;
    }
}
void mapping_opening_faults() {
    fault_vfs::install();
    const std::string bytes="!Account\nNNew account\nTBank\nB100.00\n^\n!Type:Bank\nD2009-01-01\nT-10\nPOPENING-CHOICE-SYNTHETIC-MARKER\n^\n";
    const std::vector<app::ImportAccountMapping> mappings{{0,2,app::AccountCreation{2,"New account",cad,"2009-01-01"},true}};
    for(int mode=0;mode<4;++mode){Directory d;const auto base=d.path/"base";
        {auto s=create(base);if(mode>0){app::OperationContext c;s.prepare_import_group("opening",bytes,qif::DateOrder::dmy,mappings,c);}if(mode>1){app::OperationContext c;s.resume_import_group("opening",c);}s.verify();}
        const auto identity=[&](ImportStore& s){return mode<=1?capture_attempt(s,"opening"):std::string("opening");};
        const auto ready=[&](ImportStore& s){
            const auto id=identity(s);
            if(mode==1 && !s.import_group_outcome(id)){app::OperationContext c;s.prepare_import_group(id,bytes,qif::DateOrder::dmy,mappings,c);}
        };
        const auto apply=[&](ImportStore& s){ready(s);const auto id=identity(s);app::OperationContext c;if(mode==0)s.prepare_import_group(id,bytes,qif::DateOrder::dmy,mappings,c);else if(mode==1)s.resume_import_group(id,c);else if(mode==2)s.accept_all("accept");else s.abort_import_group(id);};
        const auto done=[&](ImportStore& s){
            const auto group=s.import_group_outcome(identity(s));
            if(mode<=1 && !group)check(s.accounts().size()==1 && s.import_groups().empty());
            return group && (mode==0 || (mode==1 && group->state==app::GroupState::reviewing) || (mode==2 && group->state==app::GroupState::started) || (mode==3 && group->state==app::GroupState::aborted));
        };
        const auto verify=[&](ImportStore& s){
            s.verify();
            s.select_account(2);
            check(s.accounts().size()==2 && s.account().opening==Money(10000,cad) && s.account().opening_confirmed);
            check(s.balance()==Money(mode==0 || mode==3?10000:9000,cad));
        };
        const int positions = fault_vfs::sweep(2000, [&](int nth) {const auto path=d.path/"trial";fs::copy_file(base,path,fs::copy_options::overwrite_existing);bool fired;
            {auto s=ImportStore::open(path,password);ready(s);fault_vfs::arm(nth,nth%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{apply(s);}catch(...){if(!fault_vfs::fired)throw;}fired=fault_vfs::fired;fault_vfs::disarm();}
            {auto s=ImportStore::open(path,password);s.verify();(void)done(s);apply(s);check(done(s));verify(s);}
            return fired;
        });check(positions>0);
        for(const auto phase:{ImportPhase::before_commit,ImportPhase::after_commit}){const auto path=d.path/"crash";fs::copy_file(base,path,fs::copy_options::overwrite_existing);const auto child=fork();check(child>=0);if(child==0){auto s=ImportStore::open(path,password);ready(s);s.observer([&](auto at){if(at==phase)_exit(71);});apply(s);_exit(72);}int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71);auto s=ImportStore::open(path,password);check(done(s)==(mode!=0 && phase==ImportPhase::after_commit));apply(s);verify(s);}
        std::ifstream file(base,std::ios::binary);const std::string raw{std::istreambuf_iterator<char>(file),{}};check(raw.find("OPENING-CHOICE-SYNTHETIC-MARKER")==std::string::npos);std::cout<<"Opening choice mode "<<mode<<": "<<positions<<" write/sync positions"<<std::endl;
    }
}
void group_categories(){
    Directory d;const auto path=d.path/"categories";
    const std::string bytes="!Option:AutoSwitch\n!Account\nNFirst\nTBank\nB1,190.00\n^\nNSecond\nTCCard\nB-20\n^\n!Clear:AutoSwitch\n!Type:Cat\nNTravel\nE\n^\nNTravel:Flights\nE\n^\nNTelephone/Cellular\nE\nDSource description\n^\nNUnused\nI\n^\nNLater only\nE\n^\n!Account\nNFirst\nTBank\n^\n!Type:Bank\nD2026-01-01\nT1,200.00\nPSTARTING BALANCE\rSynthetic continuation\rTnot-an-amount\n^\nD2026-01-02\nT-10\nSTravel:Flights\n$-15\nSTelephone/Cellular\n$5\n^\n!Account\nNSecond\nTCCard\n^\n!Type:CCard\nD2026-01-03\nT-20\nLLater only\n^\n";
    const std::vector<app::ImportAccountMapping> mappings{{0,2,app::AccountCreation{2,"First",cad,"2026-01-01"},false},{1,3,app::AccountCreation{3,"Second",cad,"2026-01-01"},false}};
    {
        auto s=create(path);s.apply_category_change("existing",{app::CategoryAction::create,"travel","Travel",{},CategoryKind::leaf},0);
        s.apply_category_change("similar",{app::CategoryAction::create,"similar","Travel: Flight",{},CategoryKind::leaf},1);
        app::OperationContext capture;s.prepare_import_group("cat-captured",bytes,qif::DateOrder::dmy,mappings,capture);
        check(s.category_catalog().categories.size()==2);s.verify();
    }
    {
        auto s=ImportStore::open(path,password);check(s.startup_import_cleanup() && s.category_catalog().categories.size()==2);app::OperationContext capture;s.prepare_import_group("cat",bytes,qif::DateOrder::dmy,mappings,capture);app::OperationContext resume;s.resume_import_group("cat",resume);
        s.select_account(2);check(s.row({"cat-account-0",1}).draft->transaction.allocations()[1].category=="Telephone/Cellular");
        check(s.category_catalog().categories.size()==2 && !s.row({"cat-account-0",1}).draft->transaction.allocations()[0].category_binding);
        s.backup_to(d.path/"pending-backup",password);s.abort_import_group("cat");s.abort_import_group("cat");check(s.category_catalog().categories.size()==2);s.verify();
    }
    {auto s=ImportStore::open(path,password);check(s.import_group_outcome("cat")->state==app::GroupState::aborted && s.category_catalog().categories.size()==2);}
    {
        auto s=ImportStore::open(d.path/"pending-backup",password);s.select_account(2);

        check(s.import_groups()[0].accounts[0].proposed_opening==Money(0,cad));
        rejected([&]{s.commit("cat-account-0",revision(s,"cat-account-0"),"before-choice");});
        choose_import_categories(s,"cat");check(s.category_catalog().categories.size()==6);
        const auto publish_revision=revision(s,"cat-account-0");
        check(s.commit("cat-account-0",publish_revision,"publish-cat").after==Money(119000,cad));
        check(s.commit("cat-account-0",publish_revision,"publish-cat").after==Money(119000,cad));
        const auto entry=s.committed_entry({"cat-account-0",1});const auto& allocation=entry.current.draft.transaction.allocations()[0];
        check(allocation.category_binding && allocation.category=="Travel: Flights" && allocation.category_owner==FieldOwnership::source);
        std::string category,unused;
        for(const auto& c:s.category_catalog().categories){if(c.name=="Later only")category=c.identity;if(c.name=="Unused")unused=c.identity;}
        check(!category.empty() && !unused.empty());
        rejected([&]{s.apply_category_change("cannot-delete-pending",{app::CategoryAction::erase,category,"",{},CategoryKind::leaf},s.category_catalog().revision);});
        s.apply_category_change("delete-unused",{app::CategoryAction::erase,unused,"",{},CategoryKind::leaf},s.category_catalog().revision);
        s.apply_category_change("rename-imported",{app::CategoryAction::rename,category,"Air travel",{},CategoryKind::leaf},s.category_catalog().revision);
        s.select_account(3);check(s.batches()[0].state==app::BatchState::pending);s.commit("cat-account-1",revision(s,"cat-account-1"),"publish-second");
        check(s.committed_entry({"cat-account-1",0}).current.draft.transaction.allocations()[0].category_binding->identity==category);
        auto edit=s.committed_entry({"cat-account-1",0}).current.draft;edit.memo="Edited memo";
        auto preview=s.preview_committed_change({app::ChangeKind::correct,{"cat-account-1",0},edit,{}});
        s.apply_committed_change_with_catalog("edit",preview.request,preview.expected,preview.preview_sequence,preview.catalog_revision);
        s.verify();s.backup_to(d.path/"published-backup",password);
    }
    {auto s=ImportStore::open(d.path/"published-backup",password);check(s.category_catalog().categories.size()==6);s.verify();}
    // An unavailable transaction category rolls back creations in the same category decision.
    {auto s=create(d.path/"archived");s.opening(0,"2026-01-01",Money(0,cad));
     s.apply_category_change("create-archived",{app::CategoryAction::create,"archived","Archived",{},CategoryKind::leaf},0);
     s.apply_category_change("archive",{app::CategoryAction::archive,"archived","",{},CategoryKind::leaf},1);
     app::OperationContext c;s.prepare_import_group("archived","!Type:Cat\nNNew pending\nE\n^\nNArchived\nE\n^\n!Type:Bank\nD2026-01-01\nT-1\nLArchived\n^\n",qif::DateOrder::dmy,{{0,1,{}}},c);app::OperationContext r;s.resume_import_group("archived",r);
     rejected([&]{choose_import_categories(s,"archived");});check(s.missing_import_categories().size()==1);rejected([&]{s.commit("archived-account-0",1,"archive-conflict");});check(s.category_catalog().categories.size()==1 && s.import_groups()[0].state==app::GroupState::reviewing);s.verify();
     s.abort_import_group("archived");check(s.category_catalog().categories.size()==1);}
    // Category-only sources also require an explicit choice, before acceptance.
    {auto s=create(d.path/"only");s.opening(0,"2026-01-01",Money(0,cad));app::OperationContext c;s.prepare_import_group("only","!Type:Cat\nNUnused only\nE\n^\n",qif::DateOrder::dmy,{{0,1,{}}},c);app::OperationContext r;s.resume_import_group("only",r);check(s.category_catalog().categories.empty());choose_import_categories(s,"only");check(s.category_catalog().categories.size()==1);s.commit("only-account-0",revision(s,"only-account-0"),"only-commit");check(s.category_catalog().categories.size()==1);s.verify();}
    // The same identity can have different valid paths at different revisions.
    const auto historical_path=d.path/"historical-categories";
    const std::string batch_id="historical-account-0";
    {
        auto s=create(historical_path);s.opening(0,"2026-01-01",Money(0,cad));
        app::OperationContext capture;
        s.prepare_import_group("historical",
            "!Type:Bank\nD2026-01-02\nT-1\nLOriginal\n^\nD2026-01-03\nT-2\nLOriginal\n^\nD2026-01-04\nT-3\nLOriginal\n^\n",
            qif::DateOrder::dmy,{{0,1,{}}},capture);
        app::OperationContext resume;s.resume_import_group("historical",resume);
        choose_import_categories(s,"historical");
        auto draft=*s.row({batch_id,2}).draft;
        auto allocations=draft.transaction.allocations();
        const auto old_binding=allocations.at(0).category_binding;
        check(old_binding.has_value());
        s.apply_category_change("rename-historical",{app::CategoryAction::rename,old_binding->identity,"Renamed",{},CategoryKind::leaf},s.category_catalog().revision);
        allocations[0].category="Renamed";
        allocations[0].category_binding=CategoryBinding{old_binding->identity,s.category_catalog().revision};
        allocations[0].category_owner=FieldOwnership::manual;
        draft.transaction=draft.transaction.corrected(draft.transaction.effective_total(),std::move(allocations));
        s.save({batch_id,2},revision(s,batch_id),draft);
        s.certify({});
    }
    {
        auto s=ImportStore::open(historical_path,password);
        check(s.import_groups().at(0).accounts.at(0).reviewed_change==Money(-600,cad));
        const auto allocation=[&](std::size_t ordinal){return s.row({batch_id,ordinal}).draft->transaction.allocations().at(0);};
        const auto prior=allocation(0),repeated=allocation(1),renamed=allocation(2);
        check(prior.category=="Original" && repeated.category=="Original" && renamed.category=="Renamed");
        check(prior.category_binding && prior.category_binding==repeated.category_binding && renamed.category_binding);
        check(prior.category_binding->identity==renamed.category_binding->identity &&
              prior.category_binding->catalog_revision<renamed.category_binding->catalog_revision);
        s.verify();
    }
    no_leaks(d.path);
}
void group_transfers(){
    for(bool destination_first:{false,true}) {
        Directory d;const auto path=d.path/"group-transfer";
        const std::string bytes="!Account\nNOrigin synthetic\nTBank\nB-10\n^\n!Type:Bank\nD1/1/2026\nT-10\nL[Old destination export]\n^\n!Account\nNDestination synthetic\nTCash\nB40\n^\n!Type:Cash\n";
        {
            auto s=create(path);const std::vector<app::ImportAccountMapping> mappings{{0,2,app::AccountCreation{2,"Origin synthetic",cad,"2026-01-01"},false},{1,3,app::AccountCreation{3,"Destination synthetic",cad,"2026-01-01"},false}};
            app::OperationContext capture;s.prepare_import_group("transfers",bytes,qif::DateOrder::dmy,mappings,capture);app::OperationContext resume;s.resume_import_group("transfers",resume);

            s.select_account(2);app::TransferRequest request{};request.action=app::TransferAction::from_draft;request.link="linked";request.origin=imports::Occurrence{"transfers-account-0",0};request.allocation="source-0";request.destination=3;request.batch_revision=1;request.expected_sequence=s.transfer_sequence();s.apply_transfer("link",request);
            auto group=s.import_groups()[0];check(group.accounts[1].reviewed_change==Money(1000,cad) && group.accounts[1].balance_choice==app::ReportedBalanceChoice::fixed_zero);
            s.select_account(3);request={};request.action=app::TransferAction::accept;request.link="linked";request.expected_sequence=s.transfer_sequence();s.apply_transfer("accept",request);
            request.action=app::TransferAction::commit_local;request.expected_sequence=s.transfer_sequence()-1;rejected([&]{s.apply_transfer("stale-sequence",request);});
            check(s.committed_balance()==Money(0,cad) && s.import_groups()[0].accounts[1].proposed_opening==Money(0,cad));
            const auto commit_destination=[&]{s.select_account(3);request.action=app::TransferAction::commit_local;request.expected_sequence=s.transfer_sequence();s.apply_transfer("destination",request);check(s.committed_balance()==Money(1000,cad));};
            if(destination_first)commit_destination();
            s.select_account(2);check(s.commit("transfers-account-0",1,"origin").after==Money(-1000,cad));
            if(!destination_first)commit_destination();
            s.select_account(3);s.commit("transfers-account-1",1,"empty-account-review");s.verify();
        }
        {auto s=ImportStore::open(path,password);s.select_account(3);check(s.committed_balance()==Money(1000,cad));s.verify();}
    }
}
void group_balances(){
    for(bool reported:{false,true}) {
        Directory d;const auto path=d.path/"fixed-opening";
        const std::string bytes="!Account\nNBalance synthetic\nTBank\nB100\n^\n!Type:Bank\nD2/1/2026\nT-1\n^\n";
        {
            auto s=create(path);app::OperationContext c;
            std::vector<app::ImportAccountMapping> mappings{{0,2,app::AccountCreation{2,"Balance synthetic",cad,"2026-01-01"}}};
            fault_vfs::arm(1,SQLITE_FULL);
            rejected([&]{s.prepare_import_group("missing",bytes,qif::DateOrder::dmy,mappings,c);});
            check(!fault_vfs::fired);fault_vfs::disarm();
            check(!s.import_group_outcome("missing") && s.accounts().size()==1);
            mappings[0].use_reported_opening=reported;app::OperationContext capture;
            s.prepare_import_group("fixed",bytes,qif::DateOrder::dmy,mappings,capture);
            app::OperationContext resume;s.resume_import_group("fixed",resume);s.select_account(2);
            rejected([&]{s.review_import_balance("fixed",0,1,app::ReportedBalanceChoice::closing,"2026-01-01");});
            check(s.account().opening==Money(reported?10000:0,cad));s.verify();s.certify({});
        }
        // The exact two-close reproducer now uses only the supported fixed choice.
        for(int step=1;step<=2;++step){
            auto s=ImportStore::open(path,password);s.select_account(2);auto row=*s.row({"fixed-account-0",0}).draft;
            auto allocations=row.transaction.allocations();allocations[0].amount=Money(-100-step,cad);
            row.transaction=row.transaction.corrected(Money(-100-step,cad),allocations);
            s.save({"fixed-account-0",0},step,row);s.verify();s.certify({});s.verify();
            check(s.balance()==Money((reported?10000:0)-100-step,cad));
        }
        {auto s=ImportStore::open(path,password);s.verify();s.backup_to(d.path/"backup",password);}
        // Leaving the open marker simulates an unclean shutdown; reopening audits.
        {auto s=ImportStore::open(path,password);s.select_account(2);check(s.balance()==Money((reported?10000:0)-102,cad));s.verify();s.certify({});}
        {auto s=ImportStore::open(d.path/"backup",password);s.select_account(2);check(s.balance()==Money((reported?10000:0)-102,cad));s.verify();s.certify({});}
        {auto s=ImportStore::open(path,password);s.select_account(2);const auto preview=s.review_import_undo("fixed");s.undo_import("undo-fixed","fixed",preview.token);check(s.account().opening==Money(reported?10000:0,cad));s.verify();s.certify({});}
    }
}
void group_duplicates_and_protection(){
    {
        Directory d;auto s=create(d.path/"duplicates");s.opening(0,"2026-01-01",Money(0,cad));
        const std::string bytes="!Account\nNRepeated source\nTBank\n^\n!Type:Bank\nD1/1/2026\nT10\n^\nD1/1/2026\nT10\n^\n";
        const std::vector<app::ImportAccountMapping> mapping{{0,1,{}}};app::OperationContext capture;s.prepare_import_group("first",bytes,qif::DateOrder::dmy,mapping,capture);app::OperationContext resume;s.resume_import_group("first",resume);check(s.commit("first-account-0",1,"first-commit").included==2);
        app::OperationContext again;s.prepare_import_group("second",bytes,qif::DateOrder::dmy,mapping,again);app::OperationContext retry;check(s.prepare_import_group("second",bytes,qif::DateOrder::dmy,mapping,retry).id=="second");app::OperationContext process;s.resume_import_group("second",process);
        check(s.row({"second-account-0",0}).decision.duplicate_of==imports::Occurrence{"first-account-0",0});check(s.row({"second-account-0",1}).decision.duplicate_of==imports::Occurrence{"first-account-0",1});
        s.decide({"second-account-0",1},1,{imports::Disposition::include,{}});const auto receipt=s.commit("second-account-0",2,"repeat-commit");check(receipt.included==1 && receipt.excluded==1 && receipt.after==Money(3000,cad));s.verify();
    }
    {
        Directory d;auto s=create(d.path/"swapped");std::string bytes;std::vector<app::ImportAccountMapping> mapping;
        for(int i=0;i<2;++i){const auto name="Mapped source "+std::to_string(i);bytes+="!Account\nN"+name+"\nTBank\n^\n!Type:Bank\nD1/1/2026\nT10\n^\n";mapping.push_back({static_cast<std::size_t>(i),i+2,app::AccountCreation{i+2,name,cad,"2026-01-01"},false});}
        app::OperationContext capture;s.prepare_import_group("first",bytes,qif::DateOrder::dmy,mapping,capture);app::OperationContext resume;s.resume_import_group("first",resume);s.select_account(2);s.commit("first-account-0",1,"commit-0");s.select_account(3);s.commit("first-account-1",1,"commit-1");
        app::OperationContext again;rejected([&]{s.prepare_import_group("swap",bytes,qif::DateOrder::dmy,{{0,3,{}},{1,2,{}}},again);});check(!s.import_group_outcome("swap"));s.verify();
    }
    {
        Directory d;auto s=create(d.path/"single");s.opening(0,"2026-01-01",Money(0,cad));s.create_account(2,"Destination",cad,"2026-01-01");s.select_account(2);s.opening(0,"2026-01-01",Money(0,cad));s.select_account(1);
        const std::string bytes="D1/1/2026\nT-10\nL[Old destination export]\n^\nD2/1/2026\nTbad\n^\n";s.ingest("single",bytes,qif::DateOrder::dmy);
        app::TransferRequest request{};request.action=app::TransferAction::from_draft;request.link="single-link";request.origin=imports::Occurrence{"single",0};request.allocation="source-0";request.destination=2;request.expected_sequence=s.transfer_sequence();s.apply_transfer("assign",request);s.select_account(2);request={};request.action=app::TransferAction::accept;request.link="single-link";request.expected_sequence=s.transfer_sequence();s.apply_transfer("accept",request);request.action=app::TransferAction::commit_local;request.expected_sequence=s.transfer_sequence();rejected([&]{s.apply_transfer("blocked",request);});check(s.committed_balance()==Money(0,cad));
        s.select_account(1);imports::DraftRow repair{"2026-01-02","","",Transaction::repaired_import({},Money(100,cad),{{"","",Money(100,cad)}})};s.save({"single",1},0,repair);rejected([&]{s.discard("single",1);});test_session::close_reopen(s,d.path/"single",password);s.discard("single",1);check(s.evidence("single")==bytes && s.ledger(true).empty());s.verify();
    }
}
void basics(){
    Directory d;const auto path=d.path/"doc";setup(path);
    {
        auto s=ImportStore::open(path,password);check(s.account().identity==1);check(s.accounts().size()==2);check(s.committed_balance()==Money(9000,cad));
        check(s.batches().size()==1 && s.ledger(true).size()==1);
        rejected([&]{s.row({"japan",0});});rejected([&]{s.commit("japan",0,"wrong-account");});rejected([&]{s.discard("japan",0);});rejected([&]{s.evidence("japan");});
        rejected([&]{s.select_account(999);});check(s.account().identity==1);
        s.ingest("checking-next",input,qif::DateOrder::dmy); // independent pending workspace
        s.select_account(2);check(s.batches().size()==1);check(s.row({"japan",0}).candidates.empty());check(s.projected_balance()==Money(490,jpy));
        rejected([&]{s.ingest("checking",input,qif::DateOrder::dmy);});
        app::OperationContext context;rejected([&]{s.ingest_controlled("checking",input,qif::DateOrder::dmy,context);});
        rejected([&]{s.outcome("checking-commit");});
        std::int64_t japan_revision=0;
        if(s.rules_supported()){
            app::OperationContext context;app::RuleDefinitionImage rule;rule.identity="payee";rule.label="Synthetic rule";rule.expression="PRIVATE";rule.actions.payee_template="Reviewed";
            bool missing_category=false;try{s.save_rules("invalid-payee-only",{{rule}},0,context);}catch(const std::exception& error){missing_category=std::string_view(error.what())=="Choose a category for every rule";}check(missing_category && s.rule_image().revision==0);
            s.apply_category_change("rule-category",{app::CategoryAction::create,"reviewed","Reviewed",{},CategoryKind::leaf},0);
            rule.actions.category="reviewed";s.save_rules("rules",{{rule}},0,context);app::RuleApplyRequest request{"japan",0,1,s.category_catalog().revision,false};
            s.select_account(1);rejected([&]{s.apply_pending_rules("apply-japan",request,context);});s.select_account(2);
            const auto applied=s.apply_pending_rules("apply-japan",request,context);japan_revision=applied.batch_after;
            check(s.row({"japan",0}).draft->payee=="Reviewed");s.select_account(1);check(s.row({"checking-next",0}).draft->payee=="PRIVATE-SYNTHETIC-ACCOUNTS");rejected([&]{s.rule_apply_outcome("apply-japan");});s.select_account(2);
        }
        auto receipt=s.commit("japan",japan_revision,"japan-commit");check(receipt.before==Money(500,jpy) && receipt.after==Money(490,jpy));
        check(s.commit("japan",japan_revision,"japan-commit").after==receipt.after);
        auto edit=s.committed_entry({"japan",0}).current.draft;
        edit.transaction=edit.transaction.corrected(Money(-20,jpy),{{"","",Money(-20,jpy)}});
        auto preview=s.preview_committed_change({app::ChangeKind::correct,{"japan",0},edit,{}});
        s.select_account(1);rejected([&]{s.apply_committed_change_with_catalog("correction",preview.request,preview.expected,preview.preview_sequence,preview.catalog_revision);});
        check(s.committed_balance()==Money(9000,cad));s.select_account(2);
        s.apply_committed_change_with_catalog("correction",preview.request,preview.expected,preview.preview_sequence,preview.catalog_revision);
        check(s.committed_balance()==Money(480,jpy));check(s.committed_changes().size()==1);
        auto undo=s.preview_committed_change({app::ChangeKind::undo,{"japan",0},{},"correction"});
        s.apply_committed_change_with_catalog("undo",undo.request,undo.expected,undo.preview_sequence,undo.catalog_revision);check(s.committed_balance()==Money(490,jpy));
        if(s.bulk_supported()){
            rejected([&]{s.preview_bulk({app::ChangeKind::remove,{{"checking",0},{"japan",0}},{},{}});});
            auto bulk=s.preview_bulk({app::ChangeKind::remove,{{"japan",0}},{},{}});s.apply_bulk("bulk-japan",bulk);check(s.committed_balance()==Money(500,jpy));
            s.select_account(1);rejected([&]{s.bulk_outcome("bulk-japan");});s.select_account(2);
            auto restore=s.preview_bulk({app::ChangeKind::undo,{{"japan",0}},{},"bulk-japan"});s.apply_bulk("bulk-undo",restore);check(s.committed_balance()==Money(490,jpy));
        }
        s.create_account(2,"Japan",jpy,"2026-01-01"); // retry uses retained creation, not changed opening
        rejected([&]{s.create_account(2,"Changed",jpy,"2026-01-01");});
        s.select_account(1);check(s.committed_changes().empty());
        s.verify();s.backup_to(d.path/"backup",password);no_leaks(d.path);
    }
    for(const auto& file:{path,d.path/"backup"}){auto s=ImportStore::open(file,password);check(s.committed_balance()==Money(9000,cad));s.select_account(2);check(s.committed_balance()==Money(490,jpy));s.verify();}
    // Same currency and same bytes in another account must still be a new movement.
    auto s=ImportStore::open(path,password);s.create_account(3,"Savings",cad,"2026-01-01");s.select_account(3);s.opening(0,"2026-01-01",Money(0,cad));s.ingest("savings",input,qif::DateOrder::dmy);check(s.row({"savings",0}).candidates.empty());s.commit("savings",0,"savings-commit");s.verify();
}
void association_validation() {
    for(const char* sql:{
        "DELETE FROM source_associations WHERE source_ordinal=0",
        "INSERT INTO source_associations VALUES('evidence',1,'evidence',0)",
        "UPDATE source_associations SET ledger_ordinal=1 WHERE source_ordinal=0"}) {
        Directory d;const auto path=d.path/"association-corruption";
        {auto s=create(path);s.opening(0,"2026-01-01",Money(0,cad));s.ingest("evidence",input+input,qif::DateOrder::dmy);s.commit("evidence",0,"publish");s.verify();}
        sqlite3* db=nullptr;check(sqlite3_open(path.c_str(),&db)==SQLITE_OK);check(sqlite3_key(db,password,static_cast<int>(std::string_view(password).size()))==SQLITE_OK);
        check(sqlite3_exec(db,"DROP TRIGGER source_associations_immutable;DROP TRIGGER source_associations_keep;DROP INDEX source_membership",nullptr,nullptr,nullptr)==SQLITE_OK);
        check(sqlite3_exec(db,sql,nullptr,nullptr,nullptr)==SQLITE_OK);check(sqlite3_close(db)==SQLITE_OK);
        rejected([&]{ImportStore::open(path,password);});no_leaks(d.path);
    }
}
void validation(){
    for(const char* sql:{
        "DELETE FROM account_creations WHERE identity=2",
        "UPDATE account SET name='' WHERE singleton=2",
        "UPDATE account_creations SET opening_date='not-a-date' WHERE identity=2",
        "UPDATE batches SET account_id=999 WHERE id='japan'",
        "DELETE FROM account WHERE singleton=1"}){
        Directory d;const auto path=d.path/"doc";setup(path);
        sqlite3* db=nullptr;check(sqlite3_open(path.c_str(),&db)==SQLITE_OK);check(sqlite3_key(db,password,static_cast<int>(std::string_view(password).size()))==SQLITE_OK);
        // The raw connection does not register spentit_account_command(). Drop the triggers that call it so this corruption can be planted. open() must still reject the document.
        check(sqlite3_exec(db,"DROP TRIGGER account_creation_retained;DROP TRIGGER account_creation_immutable;DROP TRIGGER batch_account_immutable;DROP TRIGGER source_immutable;DROP TRIGGER account_name_command;DROP TRIGGER frozen_opening;DROP TRIGGER account_definition_command",nullptr,nullptr,nullptr)==SQLITE_OK);
        check(sqlite3_exec(db,sql,nullptr,nullptr,nullptr)==SQLITE_OK);check(sqlite3_close(db)==SQLITE_OK);
        rejected([&]{ImportStore::open(path,password);});no_leaks(d.path);
    }
}
std::string group_fault_source(int kind){
    if(kind>=7){const std::string l="D2026-01-01\nT-10\nLFault second\n^\n",r="D2026-01-01\nT10\nLFault first\n^\n";auto last=r;if(kind==8)last.replace(last.find("T10"),3,"Tbad");return "!Account\nNFault first\nTBank\n^\n!Type:Bank\n"+l+l+"!Account\nNFault second\nTBank\n^\n!Type:Bank\n"+last+r;}

    const auto first=kind==5?"-10":(kind==3 || kind==6)?"bad":"10";
    return std::string("!Type:Cat\nNFault category\nE\n^\nNUnused fault category\nI\n^\n!Account\nNFault first\nTBank\nB")+(kind==5?"-10":"100")+"\n^\n!Type:Bank\nD1/1/2026\nT"+first+"\nPGROUP-FAULT-MARKER\n"+(kind==5?"L[Old destination export]\n":"LFault category\n")+"^\n!Account\nNFault second\nTCash\nB"+(kind==5?"40":"-10")+"\n^\n!Type:Cash\n"+(kind==5?"":"D2/1/2026\nT-10\n^\n");
}
std::vector<app::ImportAccountMapping> group_fault_mapping(){return {{0,2,app::AccountCreation{2,"Fault first",cad,"2026-01-01"},false},{1,3,app::AccountCreation{3,"Fault second",cad,"2026-01-01"},false}};}
imports::DraftRow group_fault_repair(){return {"2026-01-01","GROUP-FAULT-MARKER","",Transaction::repaired_import({},Money(1000,cad),{{"","",Money(1000,cad)}})};}
void group_fault_setup(const fs::path& path,int kind){
    auto s=create(path);if(kind==0)return;app::OperationContext capture;s.prepare_import_group("fault",group_fault_source(kind),qif::DateOrder::dmy,group_fault_mapping(),capture);if(kind==1 || kind==7)return;
    app::OperationContext resume;s.resume_import_group("fault",resume);choose_import_categories(s,"fault");if(kind==2 || kind==6 || kind==9)return;
    if(kind==8){s.select_account(3);imports::DraftRow edit{"2026-01-01","","",Transaction::repaired_import({},Money(1000,cad),{{"Fault first","",Money(1000,cad),{},"source-0",0}})};s.save({"fault-account-1",0},1,edit);s.decide({"fault-account-1",0},2,{imports::Disposition::include,{}});return;}
    if(kind==3){s.select_account(2);s.save({"fault-account-0",0},1,group_fault_repair());test_session::close_reopen(s,path,password);return;}
    if(kind==5){s.select_account(2);app::TransferRequest r{};r.action=app::TransferAction::from_draft;r.link="fault-link";r.origin=imports::Occurrence{"fault-account-0",0};r.allocation="source-0";r.destination=3;r.batch_revision=1;r.expected_sequence=s.transfer_sequence();s.apply_transfer("link",r);s.select_account(3);r={};r.action=app::TransferAction::accept;r.link="fault-link";r.expected_sequence=s.transfer_sequence();s.apply_transfer("accept",r);}

}
void group_fault_ready(ImportStore& s,int kind){
    if(kind!=1 && kind!=7)return;
    const auto id=capture_attempt(s,"fault");
    if(!s.import_group_outcome(id)){app::OperationContext capture;s.prepare_import_group(id,group_fault_source(kind),qif::DateOrder::dmy,group_fault_mapping(),capture);}
}
void group_fault_execute(ImportStore& s,int kind){
    group_fault_ready(s,kind);
    const auto id=(kind==0 || kind==1 || kind==7)?capture_attempt(s,"fault"):std::string("fault");
    app::OperationContext context;
    if(kind==0)s.prepare_import_group(id,group_fault_source(kind),qif::DateOrder::dmy,group_fault_mapping(),context);
    else if(kind==1 || kind==7)s.resume_import_group(id,context);
    else if(kind==8)s.resolve_import_transfers("fault",context);
    else if(kind==9)s.abort_import_group("fault");
    else if(kind==2){s.select_account(2);s.correct_opening("fault-opening","2026-01-01",Money(9000,cad));}
    else if(kind==3)s.abort_import_group("fault");
    else if(kind==4){
        s.select_account(2);
        const auto current_revision=revision(s,"fault-account-0");
        const auto saved=s.outcome("publish");
        // A committed publication advances the revision. Retrying the same
        // operation must use its original request, even after a lost reply.
        if(saved)check(saved->revision+1==current_revision);
        const auto receipt=s.commit("fault-account-0",saved?saved->revision:current_revision,"publish");
        check(receipt.after==Money(1000,cad));
    }
    else if(kind==5){s.select_account(3);app::TransferRequest r{};r.action=app::TransferAction::commit_local;r.link="fault-link";r.expected_sequence=2;s.apply_transfer("publish-transfer",r);}
    else {s.select_account(2);if(s.batches()[0].revision==1)s.save({"fault-account-0",0},1,group_fault_repair());}
}
void group_validation(){
    bool restored_checked=false;
    struct Corruption {int setup_kind;bool execute;const char* sql;};
    for(const auto& item:std::vector<Corruption>{
        {4,false,"DROP TRIGGER group_mapping_immutable;UPDATE import_group_accounts SET account_id=1 WHERE source_account=0"},
        {7,true,"DROP TRIGGER transfer_versions_immutable;UPDATE transfer_versions SET payload=x'00'"},
        {7,true,"DROP TRIGGER transfer_events_immutable;UPDATE transfer_events SET request=x'00'"},
        {7,true,"DROP TRIGGER transfer_events_immutable;UPDATE transfer_events SET local_change=1"},
        {7,true,"DROP TRIGGER transfer_heads_keep;DELETE FROM transfer_heads"},
        {4,false,"DROP TRIGGER balance_events_immutable;UPDATE import_balance_events SET reviewed_change=reviewed_change+1 WHERE source_account=0"},
        {4,false,"DROP TRIGGER balance_events_immutable;UPDATE import_balance_events SET opening=opening+1 WHERE source_account=0"},
        {4,false,"DROP TRIGGER balance_history;UPDATE import_group_accounts SET opening=opening+1 WHERE source_account=0"},
        {4,true,"DROP TRIGGER group_events_keep;DELETE FROM import_group_events WHERE state=1"},
        {4,true,"DROP TRIGGER group_transition;DROP TRIGGER group_transition_history;UPDATE import_groups SET publication='missing-receipt'"},
        {4,false,"INSERT INTO retired_import_accounts(account_id,group_id) VALUES(2,'fault')"},
        {4,true,"DROP TRIGGER category_versions_immutable;UPDATE category_versions SET name='Forged unused category' WHERE id='import-cat-fault-1'"},
        {3,true,"DROP TRIGGER account_name_command;DROP TRIGGER frozen_opening;DROP TRIGGER account_definition_command;UPDATE account SET name='' WHERE singleton=2"}}){
        Directory d;const auto path=d.path/"tampered-group";group_fault_setup(path,item.setup_kind);
        if(item.setup_kind==7){auto s=ImportStore::open(path,password);app::OperationContext c;s.prepare_import_group("fault-retry",group_fault_source(7),qif::DateOrder::dmy,group_fault_mapping(),c);app::OperationContext r;s.resume_import_group("fault-retry",r);s.verify();}
        {auto s=ImportStore::open(path,password);if(item.execute && item.setup_kind!=7){if(item.setup_kind==3)test_session::close_reopen(s,path,password);group_fault_execute(s,item.setup_kind);}s.verify();if(!restored_checked)s.backup_to(d.path/"restore",password);}
        if(!restored_checked){auto restored=ImportStore::open(d.path/"restore",password);restored.verify();restored.select_account(2);check(restored.evidence("fault-account-0").find("GROUP-FAULT-MARKER")!=std::string::npos);restored_checked=true;}
        sqlite3* db=nullptr;check(sqlite3_open(path.c_str(),&db)==SQLITE_OK);check(sqlite3_key(db,password,static_cast<int>(std::string_view(password).size()))==SQLITE_OK);
        // Authenticated synthetic corruption bypasses only the relevant immutability guards.
        check(sqlite3_exec(db,item.sql,nullptr,nullptr,nullptr)==SQLITE_OK);check(sqlite3_changes(db)>0);check(sqlite3_close(db)==SQLITE_OK);
        try{rejected([&]{ImportStore::open(path,password);});}catch(const std::exception&){std::cerr<<"Corruption was not rejected: "<<item.sql<<std::endl;throw;}no_leaks(d.path);
    }
}
bool group_fault_done(ImportStore& s,int kind){
    const auto id=(kind==0 || kind==1 || kind==7)?capture_attempt(s,"fault"):std::string("fault");
    const auto saved=s.import_group_outcome(id);
    if(!saved && (kind==0 || kind==1 || kind==7)){
        check(s.accounts().size()==1 && s.import_groups().empty());
        return false;
    }
    if(kind==0){check(s.accounts().size()==3 && saved->state==app::GroupState::captured);return true;}
    check(saved.has_value());
    if(kind==1 || kind==7){const bool done=saved->state==app::GroupState::reviewing;if(kind==7){s.select_account(2);check(s.transfers().size()==(done?2:0));}return done;}
    if(kind==8){s.select_account(2);const auto count=s.transfers().size();check(count==3 || count==4);return count==4;}
    if(kind==9){const bool done=saved->state==app::GroupState::aborted;check(s.accounts().size()==3);return done;}
    if(kind==2){s.select_account(2);return s.account().opening==Money(9000,cad);}
    if(kind==3){const bool done=saved->state==app::GroupState::aborted;check(s.accounts().size()==3);check(s.category_catalog().categories.size()==2);return done;}
    if(kind==4 || kind==5){s.select_account(kind==4?2:3);const bool done=kind==4?s.outcome("publish").has_value():s.transfer_outcome("publish-transfer").has_value();check((saved->state==app::GroupState::started)==done);check(s.category_catalog().categories.size()==2);check(s.account().opening.units()==0);return done;}
    s.select_account(2);const bool done=s.row({"fault-account-0",0}).draft.has_value();check(s.batches()[0].revision==(done?2:1));return done;
}
void group_fault_recovered(const fs::path& path,int kind){
    auto s=ImportStore::open(path,password);(void)group_fault_done(s,kind);group_fault_execute(s,kind);s.verify();const auto groups=s.import_groups();
    if(kind!=3 && kind!=9)check(groups.size()==1);
    const auto group=s.import_group_outcome(groups.empty()?"fault":groups.front().id).value();
    if(kind==0)check(group.state==app::GroupState::captured && s.accounts().size()==3);
    if(kind==1 || kind==7)check(group.state==app::GroupState::reviewing && group.accounts.size()==2);
    if(kind==8){s.select_account(2);check(s.transfers().size()==4);check(s.balance()==Money(-4000,cad));s.select_account(3);check(s.balance()==Money(4000,cad));}
    if(kind==9)check(group.state==app::GroupState::aborted && s.accounts().size()==3);
    if(kind==2){s.select_account(2);check(s.account().opening==Money(9000,cad));}
    if(kind==3)check(group.state==app::GroupState::aborted && s.accounts().size()==3);
    if(kind==4)check(s.committed_balance()==Money(1000,cad));
    if(kind==5)check(s.committed_balance()==Money(1000,cad));
    if(kind==6)check(s.row({"fault-account-0",0}).draft->transaction.effective_total()==Money(1000,cad));
}
void group_faults(bool crash,int first=0,int end=10,bool preflight=false){
    check(first>=0 && first<end && end<=10);
    fault_vfs::install();
    for(int kind=first;kind<end;++kind){
        std::cout<<"Mapped fault sweep kind "<<kind<<std::endl;
        Directory fixture;
        const auto seed=fixture.path/"seed";
        group_fault_setup(seed,kind);
        int count=0;{Directory d;fs::copy_file(seed,d.path/"doc");auto s=ImportStore::open(d.path/"doc",password);group_fault_ready(s,kind);fault_vfs::arm(-1);group_fault_execute(s,kind);count=fault_vfs::seen;fault_vfs::disarm();}check(count>0);
        if(preflight)continue;
        for (const int position : fault_vfs::sweep_positions(count)){
            if(position==1 || position%25==0)std::cout<<"Mapped operation "<<kind<<", point "<<position<<"/"<<count<<std::endl;
            Directory d;const auto path=d.path/"doc";fs::copy_file(seed,path);
            if(crash){const auto child=fork();check(child>=0);if(child==0){auto s=ImportStore::open(path,password);group_fault_ready(s,kind);fault_vfs::arm(position,SQLITE_IOERR_WRITE,true,true);group_fault_execute(s,kind);_exit(0);}int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71);}
            else{auto s=ImportStore::open(path,password);group_fault_ready(s,kind);fault_vfs::arm(position,position%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{group_fault_execute(s,kind);}catch(const ImportError&){}catch(const app::OperationOutcomeUnknown&){}check(fault_vfs::fired);fault_vfs::disarm();}
            group_fault_recovered(path,kind);no_leaks(d.path);
        }
        for(const auto phase:{ImportPhase::before_commit,ImportPhase::after_commit}){Directory d;const auto path=d.path/"doc";fs::copy_file(seed,path);const auto child=fork();check(child>=0);if(child==0){auto s=ImportStore::open(path,password);group_fault_ready(s,kind);s.observer([&](ImportPhase at){if(at==phase)_exit(72);});group_fault_execute(s,kind);_exit(0);}int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==72);{auto s=ImportStore::open(path,password);check(group_fault_done(s,kind)==(kind!=0 && phase==ImportPhase::after_commit));}group_fault_recovered(path,kind);}
        std::cout<<"Group operation "<<kind<<": "<<count<<" write/sync positions"<<std::endl;
    }
}
// Run the same history across rule-enabled and rule-disabled current formats.
// Every crash case resumes the entire workflow, not only the interrupted command.
constexpr int combined_steps=16;
const std::string combined_source="!Account\nNCombined synthetic\nTBank\nB100\n^\n!Type:Bank\nD1/1/2026\nTinvalid\nPGROUP-FAULT-MARKER\nLFood\n^\n";
// Startup cleanup makes a captured attempt terminal; recovery must capture a new ID.
std::string combined_group(ImportStore& s){
    for(int attempt=0;;++attempt){const auto id=attempt?"combined-retry-"+std::to_string(attempt):"combined";const auto outcome=s.import_group_outcome(id);if(!outcome || outcome->state!=app::GroupState::aborted)return id;}
}
bool combined_done(ImportStore& s,int step){
    const auto source=combined_group(s);const imports::Occurrence combined_id{source+"-account-0",0};
    const auto group=s.import_group_outcome(source);
    if(!group)return false;
    s.select_account(step==0?1:2);
    switch(step){
    case 0:return group.has_value();
    case 1:return group->state!=app::GroupState::captured;
    case 2:return s.missing_import_categories().empty();
    case 3:return s.row(combined_id).draft.has_value();
    case 4:return s.row(combined_id).decision.disposition==imports::Disposition::include;
    case 5:return s.category_change_outcome("combined-category").has_value();
    case 6:return !s.rules_supported() || s.rule_save_outcome("combined-rules").has_value();
    case 7:return !s.rules_supported() || s.rule_apply_outcome("combined-apply").has_value();
    case 8:return s.account().opening==Money(9000,cad);
    case 9:return s.outcome("combined-commit").has_value();
    case 10:return s.committed_change_outcome("combined-correct").has_value();
    case 11:return s.committed_change_outcome("combined-undo").has_value();
    case 12:for(const auto& b:s.batches())if(b.id=="overlap")return true;return false;
    case 13:return s.row({"overlap",0}).decision.disposition==imports::Disposition::duplicate;
    case 14:return s.outcome("combined-overlap").has_value();
    case 15:return s.category_change_outcome("combined-rename").has_value();
    }return false;
}
void combined_step(ImportStore& s,int step){
    const auto source=combined_group(s);const imports::Occurrence combined_id{source+"-account-0",0};
    if(step==1 && !s.import_group_outcome(source))combined_step(s,0);
    s.select_account(step==0?1:2);app::OperationContext context;
    switch(step){
    case 0:s.prepare_import_group(source,combined_source,qif::DateOrder::dmy,{{0,2,app::AccountCreation{2,"Combined synthetic",cad,"2026-01-01"},false}},context);break;
    case 1:s.resume_import_group(source,context);break;
    case 2:{app::OperationContext c;s.resolve_import_categories(source,{},c);break;}
    case 3:s.save(combined_id,revision(s,combined_id.batch),{"2026-01-01","GROUP-FAULT-MARKER","",Transaction::repaired_import({},Money(1000,cad),{{"","",Money(1000,cad),{},"source-0",0}})});break;
    case 4:s.decide(combined_id,revision(s,combined_id.batch),{imports::Disposition::include,{}});break;
    case 5:{app::CategoryRequest request{app::CategoryAction::create,"combined-food","Food",{},CategoryKind::leaf};const auto p=s.preview_category_change(request);s.apply_category_change("combined-category",p.request,p.catalog_revision);break;}
    case 6:if(s.rules_supported()){app::RuleDefinitionImage rule;rule.identity="combined-rule";rule.label="Synthetic classification";rule.enabled=true;rule.scope=rules::Scope::transaction;rule.input=rules::InputField::payee;rule.expression="GROUP-FAULT-MARKER";rule.actions.category="combined-food";s.save_rules("combined-rules",{{rule}},s.rule_image().revision,context);}break;
    case 7:if(s.rules_supported()){rejected([&]{s.preview_pending_rules({combined_id.batch,revision(s,combined_id.batch),std::nullopt,true},context);});auto p=s.preview_pending_rules({combined_id.batch,revision(s,combined_id.batch),std::nullopt,false},context);check(p.changed==1);s.apply_pending_rules("combined-apply",{p.batch,p.batch_revision,p.ruleset_revision,p.catalog_revision,p.replace_manual},context);}break;
    case 8:s.correct_opening("combined-opening","2026-01-01",Money(9000,cad));break;
    case 9:s.commit(combined_id.batch,revision(s,combined_id.batch),"combined-commit");break;
    case 10:case 11:{app::ChangeRequest request{step==10?app::ChangeKind::correct:app::ChangeKind::undo,combined_id,{},step==11?"combined-correct":""};if(step==10){auto draft=s.committed_entry(combined_id).current.draft;auto a=draft.transaction.allocations();a[0].amount=Money(1200,cad);draft.transaction=draft.transaction.corrected(Money(1200,cad),a);request.correction=draft;}const auto p=s.preview_committed_change(request);s.apply_committed_change_with_catalog(step==10?"combined-correct":"combined-undo",p.request,p.expected,p.preview_sequence,p.catalog_revision);break;}
    case 12:s.ingest("overlap","D1/1/2026\nT10\nPGROUP-FAULT-MARKER\nLFood\n^\n",qif::DateOrder::dmy);break;
    case 13:s.decide({"overlap",0},revision(s,"overlap"),{imports::Disposition::duplicate,combined_id});break;
    case 14:s.commit("overlap",revision(s,"overlap"),"combined-overlap");break;
    case 15:{app::CategoryRequest request{app::CategoryAction::rename,"combined-food","Meals",{}};const auto p=s.preview_category_change(request);s.apply_category_change("combined-rename",p.request,p.catalog_revision);break;}
    }
}
void combined_verify(ImportStore& s){
    const imports::Occurrence combined_id{combined_group(s)+"-account-0",0};
    s.select_account(2);s.verify();exact_record_evidence(s,combined_id.batch);check(s.committed_balance()==Money(10000,cad));check(s.evidence(combined_id.batch)==combined_source);check(!s.committed_entry(combined_id).current.draft.transaction.original_imported_amount());check(s.committed_entry(combined_id).current.draft.transaction.effective_total()==Money(1000,cad));check(s.outcome("combined-overlap")->included==0 && s.outcome("combined-overlap")->excluded==1);check(s.ledger(false).size()==1);check(s.committed_changes().size()==2);
    if(s.rules_supported()){const auto binding=s.committed_entry(combined_id).current.draft.transaction.allocations()[0].category_binding;check(binding && binding->identity=="combined-food");}
}
template<class F>void isolated_combined(F work){
    // The coordinator never opens SQLCipher. Each scenario starts without the
    // previous scenario's ASan allocator/quarantine state before it forks a
    // deliberate crash child. No sanitizer checks or durability are disabled.
    const auto child=fork();check(child>=0);
    if(child==0){try{work();_exit(0);}catch(const std::exception& e){std::cerr<<e.what()<<std::endl;_exit(1);}}
    int status=0;pid_t waited;do{waited=waitpid(child,&status,0);}while(waited<0 && errno==EINTR);
    if(waited!=child || !WIFEXITED(status) || WEXITSTATUS(status)!=0)throw std::runtime_error("Isolated combined scenario failed, status "+std::to_string(status));
}
void combined_case(int interrupted,ImportPhase phase){
        Directory d;const auto path=d.path/"combined";bool supported=false;
        {auto s=create(path);supported=s.rules_supported();s.opening(0,"2026-01-01",Money(0,cad));for(int step=0;step<interrupted;++step)combined_step(s,step);}
        if(interrupted>=0 && (!supported && (interrupted==6 || interrupted==7)))return;
        if(interrupted>=0){
            const auto child=fork();check(child>=0);
            if(child==0){auto s=ImportStore::open(path,password);if(interrupted==1 && !combined_done(s,0))combined_step(s,0);s.observer([&](ImportPhase at){if(at==phase)_exit(72);});combined_step(s,interrupted);_exit(0);}
            int status=0;pid_t waited;do{waited=waitpid(child,&status,0);}while(waited<0 && errno==EINTR);
            if(waited!=child || !WIFEXITED(status) || WEXITSTATUS(status)!=72)throw std::runtime_error("Combined child exit mismatch at step "+std::to_string(interrupted)+", phase "+std::to_string(static_cast<int>(phase))+", status "+std::to_string(status));
            auto s=ImportStore::open(path,password);
            if(combined_done(s,interrupted)!=(interrupted!=0 && phase==ImportPhase::after_commit))throw std::runtime_error("Combined durable boundary mismatch at step "+std::to_string(interrupted)+", phase "+std::to_string(static_cast<int>(phase)));
        }
        {auto s=ImportStore::open(path,password);for(int step=0;step<combined_steps;++step)if(!combined_done(s,step))combined_step(s,step);combined_verify(s);s.backup_to(d.path/"restored",password);}
        {auto restored=ImportStore::open(d.path/"restored",password);combined_verify(restored);}
        no_leaks(d.path);
}
void combined_recovery(){
    for(int interrupted=-1;interrupted<combined_steps;++interrupted)
        for(const auto phase:{ImportPhase::before_commit,ImportPhase::after_commit})
            isolated_combined([&]{combined_case(interrupted,phase);});
}
void combined_io(){
    fault_vfs::install();int cases=0;
    for(int interrupted=0;interrupted<combined_steps;++interrupted)isolated_combined([&]{
        int writes=0;bool supported=false;
        {Directory d;auto s=create(d.path/"count");supported=s.rules_supported();s.opening(0,"2026-01-01",Money(0,cad));for(int step=0;step<interrupted;++step)combined_step(s,step);if(!supported && (interrupted==6 || interrupted==7))return;fault_vfs::arm(-1);combined_step(s,interrupted);writes=fault_vfs::seen;fault_vfs::disarm();}check(writes>0);
        // Representative first/middle/last write failures complement full
        // per-command sweeps; every case finishes and restores the full history.
        for(const int position:{1,(writes+1)/2,writes}){
            Directory d;const auto path=d.path/"combined";
            {auto s=create(path);s.opening(0,"2026-01-01",Money(0,cad));for(int step=0;step<interrupted;++step)combined_step(s,step);fault_vfs::arm(position,cases%2==0?SQLITE_FULL:SQLITE_IOERR_WRITE);try{combined_step(s,interrupted);}catch(const ImportError&){}fault_vfs::disarm();}
            {auto s=ImportStore::open(path,password);s.verify();(void)combined_done(s,interrupted);for(int step=0;step<combined_steps;++step)if(!combined_done(s,step))combined_step(s,step);combined_verify(s);s.backup_to(d.path/"restore",password);}
            {auto s=ImportStore::open(d.path/"restore",password);combined_verify(s);}no_leaks(d.path);++cases;
        }
        std::cout<<"Combined workflow I/O step "<<interrupted<<": "<<cases<<" cases"<<std::endl;
    });
}
void execute(ImportStore& s,bool creation){if(creation)s.create_account(3,"Savings",cad,"2026-01-01");else{s.select_account(2);s.commit("japan",0,"japan-commit");}}
void recovered(const fs::path& path,bool creation){auto s=ImportStore::open(path,password);check(s.committed_balance()==Money(9000,cad));s.select_account(2);const auto result=s.outcome("japan-commit");check(s.committed_balance()==Money(result?490:500,jpy));if(creation){check(!result);check(s.accounts().size()==2 || s.accounts().size()==3);}execute(s,creation);s.verify();}
void faults(bool crash){
    fault_vfs::install();
    for(const bool creation:{true,false}){
        int count=0;{Directory d;setup(d.path/"doc");auto s=ImportStore::open(d.path/"doc",password);fault_vfs::arm(-1);execute(s,creation);count=fault_vfs::seen;fault_vfs::disarm();}check(count>0);
        for (const int position : fault_vfs::sweep_positions(count)){Directory d;const auto path=d.path/"doc";setup(path);
            if(crash){const auto child=fork();check(child>=0);if(child==0){auto s=ImportStore::open(path,password);fault_vfs::arm(position,SQLITE_IOERR_WRITE,true,true);execute(s,creation);_exit(0);}int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==71);}
            else{{auto s=ImportStore::open(path,password);fault_vfs::arm(position,position%2?SQLITE_FULL:SQLITE_IOERR_WRITE);try{execute(s,creation);}catch(const ImportError&){}check(fault_vfs::fired);fault_vfs::disarm();}}
            recovered(path,creation);no_leaks(d.path);
        }
        for(const auto phase:{ImportPhase::before_commit,ImportPhase::after_commit}){Directory d;const auto path=d.path/"doc";setup(path);const auto child=fork();check(child>=0);if(child==0){auto s=ImportStore::open(path,password);s.observer([&](ImportPhase at){if(at==phase)_exit(72);});execute(s,creation);_exit(0);}int status=0;check(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==72);
            {auto s=ImportStore::open(path,password);s.select_account(2);check((creation?s.accounts().size()==3:s.outcome("japan-commit").has_value())==(phase==ImportPhase::after_commit));}recovered(path,creation);
        }
        std::cout<<(creation?"creation":"commit")<<": "<<count<<" write/sync positions\n";
    }
}
}
int main(int argc,char** argv){if(std::getenv("ISPENTIT_TEST_DIAGNOSTICS"))ispentit::diagnostics::Collector::instance().enable();try{std::string mode=argc>1?argv[1]:"basics";if(mode=="group_benchmark")group_benchmark();else if(mode=="basics")basics();else if(mode=="combined")combined_recovery();else if(mode=="combined_io")combined_io();else if(mode=="aliases")account_aliases_test();else if(mode=="mapping_openings"){mapping_openings();group_balances();}else if(mode=="mapping_opening_faults")mapping_opening_faults();else if(mode=="groups"){std::cout<<"Aliases"<<std::endl;account_aliases_test();std::cout<<"Snapshot"<<std::endl;group_snapshot_invalidation();std::cout<<"Groups"<<std::endl;groups();std::cout<<"Mapped"<<std::endl;mapped_transfers();std::cout<<"Categories"<<std::endl;group_categories();std::cout<<"Transfers"<<std::endl;group_transfers();group_balances();std::cout<<"Duplicates"<<std::endl;group_duplicates_and_protection();}else if(mode=="mapped_io")group_faults(false,7);else if(mode=="mapped_crashes")group_faults(true,7);else if(mode=="group_preflight")group_faults(false,0,10,true);else if(mode=="group_io" || mode=="group_crashes"){const auto scenario=argc>2?std::stoi(argv[2]):-1;group_faults(mode=="group_crashes",scenario<0?0:scenario,scenario<0?10:scenario+1);}else if(mode=="validation"){validation();group_validation();association_validation();}else if(mode=="io")faults(false);else if(mode=="crashes")faults(true);else return 2;std::cout<<"Accounts "<<mode<<" passed\n";}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
