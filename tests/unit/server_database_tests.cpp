#include "server/server_group.h"
#include <windows.h>
#include <cassert>
#include <iostream>
using namespace lobbyscreening;
int main() {
    const auto root=std::filesystem::temp_directory_path()/(L"LobbyDatabase-"+std::to_wstring(GetCurrentProcessId()));
    const auto path=root/L"local"/L"servers.sqlite3";
    std::map<std::uint64_t,GroupServer> records,loaded;
    for(unsigned i=1;i<=5000;++i) {
        GroupServer s; s.ip=i; s.port=27015; s.query_port=27016; s.steam_id=0xf000000000000000ULL+i;
        s.name=i==1?std::string("raw\xff\xfe"):"中文服务器"; s.map="c1m1_hotel";
        s.sources=server_source_bit(ServerSource::Group)|server_source_bit(ServerSource::Favorites);
        s.favorite=true; s.played_at="2026-11-29T19:00:00+08:00"; s.sources|=server_source_bit(ServerSource::History);
        s.rules["quoted\nfield"]="raw\xff\"\\value"; s.player_list.push_back({"中文玩家",5,90061});
        records.emplace(s.key(),std::move(s));
    }
    std::string error;
    assert(save_group_servers(path,records,error) && load_group_servers(path,loaded,error));
    assert(serialize_group_servers(records)==serialize_group_servers(loaded));
    records.erase(records.begin()); auto& changed=records.begin()->second; changed.name="已更新"; changed.favorite=false;
    changed.sources&=~server_source_bit(ServerSource::Favorites);
    assert(save_group_servers(path,records,error) && load_group_servers(path,loaded,error));
    assert(loaded.size()==4999 && serialize_group_servers(records)==serialize_group_servers(loaded));
    std::filesystem::remove_all(root);
    std::cout<<"SQLite preserves raw bytes, 64-bit IDs, favorites, history, rules and players across updates and deletes\n";
}
