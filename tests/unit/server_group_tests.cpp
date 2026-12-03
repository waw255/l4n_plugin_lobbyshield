#include "server/server_group.h"
#include <cassert>
#include <iostream>
#include <fstream>
#include <windows.h>

using namespace lobbyscreening;
int main() {
    assert(server_display_name("中文服务器")=="中文服务器");
    assert(server_display_name(std::string("\xb2\xe2\xca\xd4\xb7\xfe\xce\xf1\xc6\xf7"))=="测试服务器");
    assert(server_display_name(std::string("\xff\xff\xff"))=="[编码错误 - 服务器名未知]");
    assert(player_duration(1055)=="00:17:35" && player_duration(90061)=="25:01:01" && player_duration(-1)=="---");
    const auto batches = group_query_batches({1, 1, 0, 2, 4000000000u});
    assert(batches.size() == 1 && batches[0] == "grp:1i,grp:2i,grp:4000000000i");
    std::vector<std::uint32_t> many; for (int i = 1; i < 501; ++i) many.push_back(i);
    const auto split = group_query_batches(many); assert(split.size() > 1);
    for (const auto& batch : split) assert(batch.size() <= 200 && batch.front() != ',' && batch.back() != ',');
    GroupServer a; a.ip = 0x7f000001; a.port = 27015; a.query_port = 27016;
    a.name = "中文服务器 2"; a.map = "c1m1_hotel"; a.tags = "coop,normal,secure"; a.ping = 20; a.players = 2; a.capacity = 4;
    a.map_type = CampaignType::Official; a.installed = InstallState::Installed; a.refreshed = "2026-11-28T00:00:00Z";
    infer_server_gameplay(a); assert(a.mode == "coop" && a.difficulty == "normal" && a.address() == "127.0.0.1:27015");
    GroupFilters f; assert(matches_server(a, f));
    f.keywords = {"missing","中文"}; assert(matches_server(a, f)); f.keywords = {"missing"}; assert(!matches_server(a, f)); f.keyword_whitelist=false; assert(matches_server(a,f)); f.keywords={"中文服务器"}; assert(!matches_server(a,f)); f.keyword_whitelist=true; f.keywords.clear();
    f.ip_list = {"127.0.0.0/24"}; assert(!matches_server(a, f)); f.whitelist = true; assert(matches_server(a, f));
    f.ip_list = {"127.0.0.1:27016"}; assert(!matches_server(a, f)); f.ip_list = {"127.0.0.1:27015"}; assert(matches_server(a, f));
    f.ip_list.clear(); f.mode = "versus"; assert(!matches_server(a, f)); f.mode = "coop"; assert(matches_server(a, f));
    f.keywords={"missing"}; f.use_keywords=false; assert(matches_server(a,f)); f.use_keywords=true; assert(!matches_server(a,f)); f.keywords.clear();
    f.ip_list={"192.0.0.0/8"}; f.use_ips=false; assert(matches_server(a,f)); f.use_ips=true; assert(!matches_server(a,f)); f.ip_list.clear();
    f.difficulty = "hard"; assert(!matches_server(a, f)); f.difficulty.clear();
    assert(matches_server(a,f,"127.0.0.1:27015") && !matches_server(a,f,"not in this server"));
    f.keywords={"missing"}; f.use_keywords=false;
    assert(matches_server(a,f,"中文") && !matches_server(a,f,"not in this server")); f.keywords.clear(); f.use_keywords=true;
    f.map_filter = CampaignFilter::Addon; assert(!matches_server(a, f)); f.map_filter = CampaignFilter::Installed; assert(matches_server(a, f));
    f.map_filter = CampaignFilter::Any; f.map = "HOTEL"; assert(matches_server(a, f)); f.name = "3"; assert(!matches_server(a, f)); f.name.clear();
    GroupServer b = a; b.ip = 0x7f000002; b.ping = -1; b.players = 4;
    std::vector<const GroupServer*> rows{&b,&a}; sort_servers(rows, ServerSortColumn::Ping, false); assert(rows[0] == &a);
    sort_servers(rows, ServerSortColumn::Ping, true); assert(rows[0] == &a);
    sort_servers(rows, ServerSortColumn::Players, true); assert(rows[0] == &b);
    b.display_name="Alpha"; rows={&a,&b}; sort_servers(rows,ServerSortColumn::Name,false); assert(rows[0]==&b);
    sort_servers(rows,ServerSortColumn::Name,true); assert(rows[0]==&a);
    b.mode="versus"; sort_servers(rows,ServerSortColumn::Mode,false); assert(rows[0]==&a);
    sort_servers(rows,ServerSortColumn::Mode,true); assert(rows[0]==&b); b.mode=a.mode;
    GroupServer equivalent=a; equivalent.ip+=4; equivalent.refreshed="2026-11-28T08:00:00+08:00";
    b.refreshed="2026-11-27T23:59:59Z";
    rows={&equivalent,&a,&b}; sort_servers(rows,ServerSortColumn::Refreshed,false);
    assert(rows==std::vector<const GroupServer*>({&b,&a,&equivalent}));
    sort_servers(rows,ServerSortColumn::Refreshed,true);
    assert(rows==std::vector<const GroupServer*>({&a,&equivalent,&b}));
    equivalent.refreshed.clear(); b.refreshed="not a timestamp";
    rows={&equivalent,&a,&b}; sort_servers(rows,ServerSortColumn::Refreshed,false);
    assert(rows==std::vector<const GroupServer*>({&equivalent,&a,&b}));
    a.played_at="2026-11-30T08:00:00+08:00"; b.played_at="2026-11-29T23:59:00Z";
    b.refreshed="2026-12-01T00:00:00Z"; // Refresh order must not become history order.
    GroupServer unknown=a; unknown.ip+=2; unknown.played_at.clear(); unknown.last_played=0;
    GroupServer epoch=a; epoch.ip+=3; epoch.played_at.clear(); epoch.last_played=1795996770; // 2026-11-29 23:59:30 UTC.
    rows={&unknown,&b,&epoch,&a}; sort_servers(rows,ServerSortColumn::Played,true);
    assert(rows==std::vector<const GroupServer*>({&a,&epoch,&b,&unknown}));
    sort_servers(rows,ServerSortColumn::Played,false);
    assert(rows==std::vector<const GroupServer*>({&b,&epoch,&a,&unknown}));
    a.rules["测试\n规则"] = "包含\"引号\\和\n换行";
    a.player_list.push_back({"玩家\n中文", 123, 45.5f}); a.rules_known = a.players_known = true;
    const auto directory = std::filesystem::temp_directory_path() / (L"LobbyScreeningGroup-" + std::to_wstring(GetCurrentProcessId()));
    std::string error; std::map<std::uint64_t, GroupServer> records{{a.key(),a},{b.key(),b}}, loaded;
    assert(save_group_servers(directory / L"servers.sqlite3", records, error));
    assert(load_group_servers(directory / L"servers.sqlite3", loaded, error) && loaded.size() == 2);
    assert(loaded.at(a.key()).rules == a.rules && loaded.at(a.key()).player_list[0].name == a.player_list[0].name && loaded.at(a.key()).query_port == 27016);
    f.ip_list = {"127.0.0.1","10.0.0.0/8"}; assert(save_group_filters(directory / L"filters.json", f, error)); GroupFilters filters;
    assert(load_group_filters(directory / L"filters.json", filters, error) && filters.ip_list == f.ip_list && filters.whitelist == f.whitelist);
    std::vector<std::string> rules;
    assert(add_group_rule(rules,"  MY server  ",false,error) && rules[0]=="MY server");
    assert(!add_group_rule(rules,"my server",false,error));
    rules.clear(); assert(add_group_rule(rules,"127.0.0.1:27015",true,error));
    assert(!add_group_rule(rules,"127.0.0.1:70000",true,error) && !add_group_rule(rules,"127.0.0.0/33",true,error));
    { std::ofstream(directory/L"unsupported.cfg")<<"version 1\nkeywords \"old\"\n"; }
    assert(!load_group_filters(directory/L"unsupported.cfg",filters,error));
    // Loading a native "best available" profile must not turn the visible Group
    // tab into a reservation queue (the regression attempted every group server).
    HostProfile host; host.server_type="dedicated";
    assert(save_host_profile(directory/L"native-host.json",host,error));
    HostProfile loaded_host; assert(load_host_profile(directory/L"native-host.json",loaded_host,error));
    const std::vector<const GroupServer*> visible{&b,&a};
    auto plan=plan_host_start(loaded_host,visible);
    assert(plan.native_start && plan.servers.empty() && plan.profile.server_type=="dedicated");
    for(const char* type:{"official","local"}) {
        host.server_type=type; plan=plan_host_start(host,visible);
        assert(plan.native_start && plan.servers.empty() && plan.profile.server_type==type);
    }
    host.server_type="group";
    plan=plan_host_start(host,visible);
    assert(!plan.native_start && plan.servers==std::vector<std::uint64_t>({b.key(),a.key()}));
    host.server_type="dedicated"; host.server_source=3; host.other_servers[2]={a.address()};
    assert(save_host_profile(directory/L"favorite-host.json",host,error) && load_host_profile(directory/L"favorite-host.json",loaded_host,error));
    plan=plan_host_start(loaded_host,visible);
    assert(!plan.native_start && plan.profile.server_type=="dedicated" && plan.servers==std::vector<std::uint64_t>({a.key()}));
    host.other_servers[2].clear();
    plan=plan_host_start(host,visible);
    assert(plan.native_start && plan.servers.empty());
    host.server_type="dedicated"; host.server_source=0; host.group_servers={a.address()};
    plan=plan_host_start(host,visible);
    assert(!plan.native_start && plan.profile.server_type=="dedicated" && plan.servers.size()==1);
    host.server_type="local"; host.server_source=0;
    plan=plan_host_start(host,visible,a.key());
    assert(!plan.native_start && plan.profile.server_type=="group" && plan.servers==std::vector<std::uint64_t>({a.key(),b.key()}));
    assert(plan_host_start(loaded_host,{}).servers.empty()); // Explicit choices still respect the visible list.

    std::filesystem::remove_all(directory);
    std::cout << "Group discovery batches, filtering, address identity, sorting, persistence and host server queue passed\n";
}
