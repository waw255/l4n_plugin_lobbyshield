#include "steam/steam_server_api.h"
#include "steam/steam.h"
#include <cassert>
#include <iostream>
#include <windows.h>
using namespace lobbyscreening;
namespace { std::uint64_t now = 1000; std::uint64_t clock_now() { return now; } }
int wmain(int argc, wchar_t** argv) {
    assert(argc == 2); const auto library = LoadLibraryW(argv[1]); assert(library);
    auto pump = reinterpret_cast<void (__cdecl*)()>(GetProcAddress(library, "FakeServersPump"));
    auto scenario = reinterpret_cast<void (__cdecl*)(int)>(GetProcAddress(library, "FakeServersScenario"));
    auto requests = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(library, "FakeServersRequests"));
    auto pending = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(library, "FakeServersPending"));
    auto maximum = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(library, "FakeServersMaxPending"));
    auto valid = reinterpret_cast<bool (__cdecl*)()>(GetProcAddress(library, "FakeServersValid"));
    auto favorite_flags=reinterpret_cast<std::uint32_t(__cdecl*)(std::uint32_t)>(GetProcAddress(library,"FakeServersFavoriteFlags"));
    auto ping_requests=reinterpret_cast<int(__cdecl*)(std::uint32_t,std::uint16_t)>(GetProcAddress(library,"FakeServersPingRequests"));
    auto cancelled=reinterpret_cast<int(__cdecl*)()>(GetProcAddress(library,"FakeServersCancelled"));
    assert(pump && scenario && requests && pending && maximum && valid && favorite_flags && ping_requests && cancelled);
    const auto directory = std::filesystem::temp_directory_path() / (L"LobbyScreeningServersAPI-" + std::to_wstring(GetCurrentProcessId()));
    {
        ServerGroupService service(directory, clock_now);
        service.initialize();
        // Finish the unrelated asynchronous map index before asserting that
        // cancelled Steam callbacks cannot change the catalog revision.
        const auto maps_deadline=GetTickCount64()+5000;
        while(!controller().maps_finished() && GetTickCount64()<maps_deadline) Sleep(1);
        assert(controller().maps_finished()); service.tick();
        assert(service.search()); service.tick();
        for (int i = 0; i < 10 && service.searching(); ++i) { pump(); now += 300; service.tick(); }
        assert(!service.searching() && service.records().size() == 7 && requests() > 1 && valid());
        assert(service.search(ServerSource::Internet)); service.tick();
        const auto before_completed_batch=requests(); pump(); service.tick();
        now+=249; service.tick(); assert(service.searching() && requests()==before_completed_batch);
        ++now; service.tick(); assert(!service.searching() && requests()==before_completed_batch);
        assert(service.clear(ServerSource::Internet));
        std::vector<std::uint64_t> keys; for (const auto& item : service.records()) keys.push_back(item.first);
        assert(service.refresh(keys)); service.tick(); assert(pending() == 4);
        for (int i = 0; i < 5 && service.refreshing(); ++i) { pump(); now += 300; service.tick(); }
        assert(!service.refreshing() && service.refresh_done() == 7 && maximum() == 4 && valid());
        for(const auto key:keys) assert(ping_requests(service.records().at(key).ip,27016)==1);
        assert(service.refresh({keys[0]}, true)); now += 300; service.tick(); pump(); service.tick();
        const auto& server = service.records().at(keys[0]);
        assert(server.rules_known && server.players_known && server.rules.at("z_difficulty") == "hard" && server.player_list[0].name == "测试玩家");
        assert(!server.rules_refreshed.empty() && !server.players_refreshed.empty());
        const auto old_revision = service.revision();
        assert(service.refresh(keys)); now += 300; service.tick(); pump(); service.stop_refresh(); service.tick();
        assert(service.revision() == old_revision && !service.refreshing() && pending() == 0);
        scenario(1); assert(service.refresh(keys)); service.tick(); assert(pending() == 4);
        now += 10001; service.tick(); assert(service.refresh_done() == 4 && pending() == 3);
        service.stop_refresh(); assert(pending() == 0);
        assert(service.search()); service.tick(); const auto size = service.records().size();
        service.stop_search(); pump(); service.tick(); assert(service.records().size() == size && !service.searching());
        scenario(0); assert(service.search()); service.tick(); const auto stopped_revision = service.revision();
        pump(); service.stop_search(); service.tick(); assert(service.revision() == stopped_revision);
        scenario(2); assert(service.search()); service.tick(); pump(); service.tick(); service.stop_search();
        assert(service.records().at(keys[0]).rules_known && !service.records().at(keys[0]).responded && service.records().at(keys[0]).ping == -1);
        scenario(0);
        assert(service.search(ServerSource::Internet)); service.tick(); pump(); service.tick(); now+=300; service.tick();
        assert(service.records().size()==14 && valid());
        assert(service.records().at(keys[0]).sources==server_source_bit(ServerSource::Group));
        assert(service.records().at(keys[0]+(100ULL<<16)).sources==server_source_bit(ServerSource::Internet));
        assert(service.filters(ServerSource::Group).use_keywords && service.filters(ServerSource::Internet).use_ips);
        assert(!service.filters(ServerSource::History).use_keywords && !service.filters(ServerSource::Favorites).use_ips);
        assert(service.set_favorite(keys[0],true) && favorite_flags(service.records().at(keys[0]).ip)==1);
        service.record_played(service.records().at(keys[0]).ip,27015,"maps/c2m1_highway.bsp");
        const auto& played=service.records().at(keys[0]);
        assert(played.map=="c2m1_highway" && !played.rules_known && !played.players_known);
        assert(played.rules.empty() && played.player_list.empty() && played.rules_refreshed.empty() && played.players_refreshed.empty());
        assert(favorite_flags(service.records().at(keys[0]).ip)==3);
        assert(service.set_favorite(keys[0],false) && favorite_flags(service.records().at(keys[0]).ip)==2 && !service.records().at(keys[0]).favorite);
        assert(service.set_favorite(keys[1],true));
        assert(service.clear(ServerSource::Internet)); assert(!service.clear_pending() && service.records().size()==7 && service.records().at(keys[1]).favorite);
        const auto temp=directory/L"temp"/L"favorites-clear.sqlite3";
        assert(service.clear(ServerSource::Favorites) && service.clear_pending() && service.clear_remaining_ms()==30000);
        assert(!service.records().at(keys[1]).favorite && !service.clear(ServerSource::Favorites));
        std::map<std::uint64_t,GroupServer> staged,stored; std::string clear_error;
        assert(load_group_servers(temp,staged,clear_error) && staged.size()==1 && staged.at(keys[1]).favorite);
        assert(load_group_servers(directory/L"servers.sqlite3",stored,clear_error) && !stored.at(keys[1]).favorite);
        now+=29999; service.tick(); assert(service.clear_pending() && service.clear_remaining_ms()==1);
        assert(service.undo_clear() && !service.clear_pending() && service.records().at(keys[1]).favorite && !std::filesystem::exists(temp));
        now+=30000; service.tick(); assert(service.records().at(keys[1]).favorite);
        assert(service.clear(ServerSource::Favorites)); now+=30000; service.tick();
        assert(!service.clear_pending() && !service.undo_clear() && !std::filesystem::exists(temp) && !service.records().at(keys[1]).favorite);
        assert(service.set_favorite(keys[1],true));
        service.filters().ip_list = {"127.0.0.0/8"}; service.save_filters();
        service.filters(ServerSource::Internet).name="internet only"; service.save_filters(ServerSource::Internet);
        service.filters(ServerSource::Favorites).use_keywords=true; service.save_filters(ServerSource::Favorites);
        assert(service.clear(ServerSource::Favorites) && std::filesystem::exists(temp)); // A pending move survives normal exit.
    }
    { ServerGroupService restored(directory, clock_now); restored.initialize(); assert(restored.records().size() == 7 && restored.filters().ip_list == std::vector<std::string>{"127.0.0.0/8"});
      assert(restored.filters(ServerSource::Internet).name=="internet only" && restored.filters(ServerSource::Favorites).use_keywords);
      int history=0,favorites_count=0; for(const auto& item:restored.records()) { history+=!item.second.played_at.empty(); favorites_count+=item.second.favorite; }
      assert(history==1 && favorites_count==1);
      assert(!std::filesystem::exists(directory/L"temp"/L"favorites-clear.sqlite3"));
    }
    {
        ServerGroupService service(directory/L"manual-favorites",clock_now);
        const auto key=(0x7f000032ULL<<16)|27015;
        const auto failed_key=(0x7f000033ULL<<16)|27015;
        const auto other_port=(0x7f000032ULL<<16)|27017;
        const auto history_key=(0x7f000034ULL<<16)|27015;
        for(const char* invalid:{"","127.0.0.50","127.0.0.50:0","127.0.0.50:65536","127.0.0.500:27015","0.0.0.0:27015"})
            assert(!service.add_favorite(invalid) && service.records().empty());
        assert(service.add_favorite(" 127.0.0.50:27015 \r\n")==key);
        assert(service.records().size()==1 && service.records().at(key).favorite && service.records().at(key).played_at.empty());
        assert(service.records().at(key).sources==server_source_bit(ServerSource::Favorites) && favorite_flags(0x7f000032)==1);
        assert(service.refreshing()); service.tick(); assert(pending()==1 && ping_requests(0x7f000032,27015)==1);
        assert(service.add_favorite("127.0.0.50:27015")==key && service.records().size()==1 && service.refresh_total()==1);
        now+=300; service.tick(); assert(ping_requests(0x7f000032,27015)==1); // In-flight duplicate does not restart.
        pump(); now+=300; service.tick(); assert(!service.refreshing() && service.records().at(key).responded && !service.records().at(key).name.empty());
        assert(service.records().at(key).favorite);
        scenario(3); assert(service.add_favorite("127.0.0.51:27015")==failed_key); service.tick(); pump(); service.tick();
        assert(service.records().at(failed_key).favorite && !service.records().at(failed_key).responded);
        assert(!service.records().at(failed_key).error.empty());
        scenario(0); now+=10000; service.tick(); assert(ping_requests(0x7f000033,27015)==1); // No background retry loop.
        assert(service.add_favorite("127.0.0.50:27017")==other_port && service.records().size()==3);
        service.tick(); pump(); now+=300; service.tick();
        assert(service.records().at(other_port).favorite && service.records().at(other_port).responded);
        // Recording a connection appends a one-off ping without cancelling the
        // current detail batch. It does not inherit that batch's player/rule work.
        assert(service.refresh({key,other_port},true)); service.tick(); assert(pending()==6);
        const auto cancellations=cancelled();
        service.record_played(0x7f000034,27015,"");
        const auto played_at=service.records().at(history_key).played_at;
        const auto last_played=service.records().at(history_key).last_played;
        assert(!played_at.empty() && last_played && service.refresh_total()==3 && cancelled()==cancellations);
        now+=300; service.tick(); assert(pending()==7 && ping_requests(0x7f000034,27015)==1);
        assert(service.add_favorite("127.0.0.52:27015")==history_key && service.refresh_total()==3 && cancelled()==cancellations);
        pump(); now+=300; service.tick(); assert(!service.refreshing() && service.refresh_done()==3);
        const auto& visited=service.records().at(history_key);
        assert(visited.favorite && visited.played_at==played_at && visited.last_played==last_played && visited.responded);
        assert(!visited.rules_known && !visited.players_known && visited.sources==(server_source_bit(ServerSource::Favorites)|server_source_bit(ServerSource::History)));
        assert(service.records().at(key).rules_known && service.records().at(other_port).players_known);
        now+=10000; service.tick(); assert(pending()==0 && ping_requests(0x7f000034,27015)==1);
    }
    {
        ServerGroupService restored(directory/L"manual-favorites",clock_now); restored.initialize();
        const auto& visited=restored.records().at((0x7f000034ULL<<16)|27015);
        assert(visited.favorite && !visited.played_at.empty() && visited.last_played && !visited.name.empty());
        assert(restored.records().size()==4 && !restored.refreshing());
    }
    {
        // Restoring favorites must not resurrect another source cleared during the grace period.
        const auto separate=directory/L"undo-isolation"; GroupServer only; only.ip=0x01020304; only.port=27015;
        only.favorite=true; only.sources=server_source_bit(ServerSource::Favorites)|server_source_bit(ServerSource::History);
        only.played_at="2026-11-29T19:00:00+08:00"; std::string error;
        assert(save_group_servers(separate/L"servers.sqlite3",{{only.key(),only}},error));
        ServerGroupService isolated(separate,clock_now); isolated.initialize();
        assert(isolated.clear(ServerSource::Favorites) && isolated.clear(ServerSource::History) && isolated.records().empty());
        assert(isolated.clear_pending() && isolated.undo_clear() && isolated.records().size()==1);
        const auto& restored=isolated.records().at(only.key());
        assert(restored.favorite && restored.played_at.empty() && restored.sources==server_source_bit(ServerSource::Favorites));
        assert(isolated.clear(ServerSource::Favorites)); now+=30000; isolated.tick();
        assert(isolated.records().empty() && !isolated.clear_pending());
    }
    // A full discovery cache must still record a newly played server without
    // evicting a favorite or a previous history entry.
    const auto full_directory=directory/L"full";
    std::map<std::uint64_t,GroupServer> full;
    for(std::uint32_t i=1;i<=5000;++i) {
        GroupServer entry; entry.ip=i; entry.port=27015; entry.query_port=27016;
        if(i==1) { entry.favorite=true; entry.sources|=server_source_bit(ServerSource::Favorites); }
        if(i==2) { entry.played_at="2026-11-29T00:00:00+08:00"; entry.sources|=server_source_bit(ServerSource::History); }
        full.emplace(entry.key(),std::move(entry));
    }
    std::string error;
    assert(save_group_servers(full_directory/L"servers.sqlite3",full,error));
    {
        ServerGroupService service(full_directory,clock_now);
        service.record_played(6000,27015,"maps/c1m1_hotel.bsp");
        const auto new_key=(6000ULL<<16)|27015;
        assert(service.records().size()==5000 && service.records().count(new_key));
        assert(service.records().at(new_key).map=="c1m1_hotel");
        assert(service.records().at((1ULL<<16)|27015).favorite);
        assert(!service.records().at((2ULL<<16)|27015).played_at.empty());
        assert(service.add_favorite("0.0.23.113:27015"));
        assert(service.records().size()==5000 && service.records().at((6001ULL<<16)|27015).favorite);
        assert(service.records().at((1ULL<<16)|27015).favorite && !service.records().at((2ULL<<16)|27015).played_at.empty());
    }
    std::filesystem::remove_all(directory);
    std::cout << "Steam group ABI, batching, deduplication, bounded refresh, query ports, details, cancellation, timeouts and persistence passed\n";
}
