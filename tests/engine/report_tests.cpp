#include <ispentit/reports.hpp>
#include <ispentit/import_review.hpp>
#include <iostream>
#include <source_location>
using namespace ispentit;
using namespace ispentit::reports;
void check(bool ok,const std::source_location where=std::source_location::current()){if(!ok)throw std::runtime_error("Report assertion at "+std::to_string(where.line()));}
template<class F>void rejects(F f){bool failed=false;try{f();}catch(const std::exception&){failed=true;}check(failed);}
int main(){try{
    const auto resolve=[](std::initializer_list<Period> periods,std::string_view today){
        return resolve_period(periods,today,periods.size()-1);
    };
    auto range=resolve({{"six_months"}},"2026-01-12");check(range.start=="2025-07-01" && range.end=="2025-12-31");
    range=resolve({{"last_quarter"}},"2026-02-01");check(range.start=="2025-10-01" && range.end=="2025-12-31");
    auto prior=resolve({{"custom","2024-02-29","2024-02-29"},{"previous_year"},{"previous_year"}},"2026-01-01");
    check(prior.start=="2023-02-28" && prior.end=="2023-02-28");
    rejects([&]{resolve({{"custom","2026-02-29","2026-03-01"}},"2026-01-01");});
    rejects([&]{resolve({{"custom","2026-03-01","2026-02-01"}},"2026-01-01");});
    rejects([&]{resolve({{"last_year"}},"0001-01-01");});
    rejects([&]{resolve({{"prior_year_same_period"}},"2026-01-01");});
    rejects([&]{resolve({{"custom","0001-01-01","0001-01-31"},{"prior_calendar_month"}},"2026-01-01");});
    check(resolve({{"this_year"}},"9999-12-31").end=="9999-12-31");
    check(resolve({{"ytd"}},"2026-11-04").end=="2026-11-04");
    check(resolve({{"prior_calendar_month"}},"2026-01-12").end=="2025-12-31");
    check(resolve({{"prior_calendar_year"}},"2026-01-12").end=="2025-12-31");
    check(resolve({{"this_month"},{"last_month"},{"last_month"}},"2026-05-19").end=="2026-04-30");
    check(resolve({{"this_year"},{"last_year"},{"last_year"}},"2026-05-19").end=="2025-12-31");
    range=resolve({{"this_month"},{"prior_calendar_month"},{"prior_calendar_month"}},"2026-05-19");
    check(range.start=="2026-03-01" && range.end=="2026-03-31");
    range=resolve({{"this_year"},{"prior_calendar_year"},{"prior_calendar_year"},{"prior_calendar_year"},{"prior_calendar_year"}},"2026-05-19");
    check(range.start=="2022-01-01" && range.end=="2022-12-31");
    range=resolve({{"this_month"},{"prior_calendar_year"},{"prior_calendar_month"}},"2026-05-19");
    check(range.start=="2024-12-01" && range.end=="2024-12-31");
    const std::vector<Period> ytd{{"ytd"},{"prior_year_same_period"},{"prior_year_same_period"},{"prior_year_same_period"},{"prior_year_same_period"}};
    check(resolve_period(ytd,"2024-02-29",1).end=="2023-02-28");
    check(resolve_period(ytd,"2024-02-29",4).end=="2020-02-29");
    check(resolve_period(ytd,"2024-03-19",4).end=="2020-03-19");
    check(resolve_period(ytd,"2025-01-01",4).end=="2021-01-01");
    const Currency cad("CAD"),usd("USD");
    Definition d{"report","Spending","bar",{1,2},{"food","income",""},{{"custom","2026-01-01","2026-01-31"},{"custom","2026-01-01","2026-01-01"}}};
    std::vector<Category> categories{{"food","Food"},{"income","Income"},{"","Uncategorized"}};
    std::vector<Entry> entries;
    const auto add=[&](int account,std::string category,std::int64_t units,const Currency& currency,std::string date,bool transfer=false){entries.push_back({account,"Account","batch",std::to_string(entries.size()),date,"Payee","Memo",category,entries.size(),Money(units,currency),transfer,false});};
    add(1,"food",-10000,cad,"2026-01-01");add(1,"food",2000,cad,"2026-01-31");add(1,"income",500000,cad,"2026-01-02");add(1,"",-300,cad,"2026-01-01");
    add(1,"food",-90000,cad,"2026-01-01",true);add(3,"food",-80000,cad,"2026-01-01");add(1,"food",-70000,cad,"2026-02-01");add(2,"food",-1200,usd,"2026-01-01");
    auto snapshot=calculate(d,"2026-11-04",entries,categories,{cad,usd});check(snapshot.currencies.size()==2);
    check(snapshot.currencies[0].totals[0].amount.units()==-491700);check(snapshot.currencies[0].totals[1].amount.units()==10300);check(snapshot.currencies[1].totals[0].amount.units()==1200);
    check(snapshot.currencies[0].rows[0].category.id=="food" && snapshot.currencies[0].rows[0].cells[0].amount.units()==8000);
    for(const auto& currency:snapshot.currencies)for(const auto& row:currency.rows)for(const auto& cell:row.cells){std::vector<Money> terms;for(auto index:cell.entries)terms.push_back(-snapshot.entries[index].amount);check(imports::sum(currency.currency,terms)==cell.amount);}
    d.graph="grouped_bar";auto grouped=calculate(d,"2026-11-04",entries,categories,{cad,usd});
    check(grouped.periods[0].start==snapshot.periods[0].start && grouped.periods[1].start==snapshot.periods[1].start);
    for(std::size_t c=0;c<snapshot.currencies.size();++c)for(std::size_t r=0;r<snapshot.currencies[c].rows.size();++r)for(std::size_t p=0;p<snapshot.periods.size();++p){
        check(grouped.currencies[c].rows[r].category.id==snapshot.currencies[c].rows[r].category.id);
        check(grouped.currencies[c].rows[r].cells[p].amount==snapshot.currencies[c].rows[r].cells[p].amount);
    }
    d.categories={"food"};entries.clear();add(1,"food",INT64_MIN,cad,"2026-01-01");rejects([&]{calculate(d,"2026-11-04",entries,categories,{cad});});
    add(1,"food",1,cad,"2026-01-01");check(calculate(d,"2026-11-04",entries,categories,{cad}).currencies[0].totals[0].amount.units()==INT64_MAX);
    add(1,"food",INT64_MAX,cad,"2026-01-01");check(calculate(d,"2026-11-04",entries,categories,{cad}).currencies[0].totals[0].amount.units()==0);
    d.categories={"missing"};rejects([&]{calculate(d,"2026-11-04",entries,categories,{cad});});
    d.categories={"food"};entries.clear();add(1,"food",100,cad,"");rejects([&]{calculate(d,"2026-11-04",entries,categories,{cad});});
    d.categories={"auto","gas","repairs"};entries.clear();
    add(1,"auto",-10000,cad,"2026-01-01");add(1,"gas",-5000,cad,"2026-01-01");add(1,"repairs",-2500,cad,"2026-01-01");
    auto direct=calculate(d,"2026-11-04",entries,{{"auto","Auto"},{"gas","Auto: Gas"},{"repairs","Auto: Repairs"}},{cad});
    check(direct.currencies[0].rows.size()==3 && direct.currencies[0].totals[0].amount.units()==17500 && direct.currencies[0].totals[1].amount.units()==17500);
    d.categories={"food","empty","offset","later","refund"};entries.clear();
    add(1,"food",-10000,cad,"2026-01-15");
    add(1,"offset",-5000,cad,"2026-01-10");add(1,"offset",5000,cad,"2026-01-10");
    add(1,"later",-2500,cad,"2026-01-01");add(1,"later",2500,cad,"2026-01-20");
    add(1,"refund",10000,cad,"2026-01-15");
    auto hidden=calculate(d,"2026-11-04",entries,{{"food","Food"},{"empty","Empty"},{"offset","Offset"},{"later","Later"},{"refund","Refund"}},{cad,usd});
    check(hidden.currencies.size()==2 && hidden.currencies[0].rows.size()==3 && hidden.currencies[1].rows.empty());
    check(hidden.currencies[0].rows[0].category.id=="food" && hidden.currencies[0].rows[0].cells[0].amount.units()==10000);
    check(hidden.currencies[0].rows[1].category.id=="later" && hidden.currencies[0].rows[1].cells[0].amount.units()==0 && hidden.currencies[0].rows[1].cells[1].amount.units()==2500);
    check(hidden.currencies[0].rows[2].category.id=="refund" && hidden.currencies[0].rows[2].cells[0].amount.units()==-10000);
    for(const auto& row:hidden.currencies[0].rows)check(row.category.id!="empty" && row.category.id!="offset");
    check(hidden.currencies[0].totals[0].amount.units()==0 && hidden.currencies[0].totals[0].entries.size()==6);
    check(hidden.currencies[0].totals[1].amount.units()==2500 && hidden.currencies[0].totals[1].entries.size()==1);
    check(hidden.currencies[1].totals[0].amount.units()==0 && hidden.currencies[1].totals[1].amount.units()==0);
    d.periods=ytd;d.categories={"food"};entries.clear();
    add(1,"food",-100,cad,"2022-03-19");
    add(1,"food",-200,cad,"2022-03-20");
    auto compared=calculate(d,"2024-03-19",entries,{{"food","Food"}},{cad});
    check(compared.periods[2].start=="2022-01-01" && compared.periods[2].end=="2022-03-19");
    check(compared.currencies[0].totals[2].amount.units()==100 && compared.currencies[0].totals[2].entries==std::vector<std::size_t>{0});
    std::cout<<"Exact report reconciliation, currencies, signs and boundaries passed\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
