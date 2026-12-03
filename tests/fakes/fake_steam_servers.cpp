#include "steam/steam_server_api.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <windows.h>

using namespace lobbyscreening;
namespace {
struct List { ServerListResponse* callback; bool pending = true; bool internet=false; };
struct Query { int kind; void* callback; std::uint32_t ip; std::uint16_t port; };
std::map<void*, List> lists;
std::map<int, Query> queries;
std::uintptr_t serial = 0;
int query_serial = 0, requests = 0, cancelled = 0, max_queries = 0, scenario = 0;
bool filters_ok = true, ports_ok = true;
struct Favorite { std::uint32_t flags=0; std::uint16_t port=0,query=0; };
std::map<std::uint32_t,Favorite> favorites;
std::map<std::uint64_t,int> ping_requests;
SteamServerItem item(int index) {
    SteamServerItem s; s.ip = 0x7f000001 + index; s.connection_port = 27015; s.query_port = 27016;
    s.ping = 25 + index; s.responded = true; s.players = 1; s.capacity = 4;
    strcpy_s(s.map, "c1m1_hotel"); strcpy_s(s.directory, "left4dead2"); strcpy_s(s.tags, "coop,normal");
    sprintf_s(s.name, "测试组服务器 %d", index); return s;
}
int query(int kind, void* callback, std::uint32_t ip, std::uint16_t port) {
    ports_ok = ports_ok && port>0;
    if(kind==0) ++ping_requests[(static_cast<std::uint64_t>(ip)<<16)|port];
    const int id = ++query_serial; queries[id] = {kind, callback, ip, port};
    max_queries = (std::max)(max_queries, static_cast<int>(queries.size())); return id;
}
}
extern "C" {
__declspec(dllexport) void* __cdecl SteamAPI_SteamMatchmakingServers_v002() { return &requests; }
__declspec(dllexport) int __cdecl SteamAPI_ISteamFriends_GetClanCount(void*) { return 55; }
__declspec(dllexport) std::uint64_t __cdecl SteamAPI_ISteamFriends_GetClanByIndex(void*, int index) { return 0x0170000000000000ULL + index + 1; }
__declspec(dllexport) void* __cdecl SteamAPI_ISteamMatchmakingServers_RequestInternetServerList(void*, std::uint32_t app, SteamServerFilter** f, std::uint32_t count, ServerListResponse* callback) {
    ++requests;
    filters_ok = filters_ok && app == 550 && (count==1 || count==2) && !strcmp((*f)[0].key, "gamedir") && !strcmp((*f)[0].value,"left4dead2") &&
        (count==1 || (!strcmp((*f)[1].key, "gamedataor") && strstr((*f)[1].value,"grp:") && strlen((*f)[1].value) <= 200));
    void* id = reinterpret_cast<void*>(++serial); lists[id] = {callback,true,count==1}; return id;
}
__declspec(dllexport) SteamServerItem* __cdecl SteamAPI_ISteamMatchmakingServers_GetServerDetails(void*, void* request, int index) { static SteamServerItem s; s = item(index+(lists.at(request).internet?100:0)); return &s; }
__declspec(dllexport) int __cdecl SteamAPI_ISteamMatchmaking_AddFavoriteGame(void*,std::uint32_t app,std::uint32_t ip,std::uint16_t port,std::uint16_t query,std::uint32_t flags,std::uint32_t time) {
    filters_ok=filters_ok && app==550 && (flags==1 || flags==2) && port>0 && query>0 && time>0;
    auto& value=favorites[ip]; value.flags|=flags; value.port=port; value.query=query; return 0;
}
__declspec(dllexport) bool __cdecl SteamAPI_ISteamMatchmaking_RemoveFavoriteGame(void*,std::uint32_t app,std::uint32_t ip,std::uint16_t port,std::uint16_t query,std::uint32_t flags) {
    filters_ok=filters_ok && app==550 && port>0 && query>0 && flags==1; favorites[ip].flags&=~flags; return true;
}
__declspec(dllexport) std::uint32_t __cdecl FakeServersFavoriteFlags(std::uint32_t ip) { return favorites[ip].flags; }
__declspec(dllexport) void __cdecl SteamAPI_ISteamMatchmakingServers_CancelQuery(void*, void* request) { const auto it = lists.find(request); if (it != lists.end()) it->second.pending = false; ++cancelled; }
__declspec(dllexport) void __cdecl SteamAPI_ISteamMatchmakingServers_ReleaseRequest(void*, void* request) { lists.erase(request); }
__declspec(dllexport) int __cdecl SteamAPI_ISteamMatchmakingServers_PingServer(void*, std::uint32_t ip, std::uint16_t port, ServerPingResponse* c) { return query(0,c,ip,port); }
__declspec(dllexport) int __cdecl SteamAPI_ISteamMatchmakingServers_ServerRules(void*, std::uint32_t ip, std::uint16_t port, ServerRulesResponse* c) { return query(1,c,ip,port); }
__declspec(dllexport) int __cdecl SteamAPI_ISteamMatchmakingServers_PlayerDetails(void*, std::uint32_t ip, std::uint16_t port, ServerPlayersResponse* c) { return query(2,c,ip,port); }
__declspec(dllexport) void __cdecl SteamAPI_ISteamMatchmakingServers_CancelServerQuery(void*, int id) { queries.erase(id); ++cancelled; }
__declspec(dllexport) void __cdecl FakeServersScenario(int value) { scenario = value; }
__declspec(dllexport) int __cdecl FakeServersRequests() { return requests; }
__declspec(dllexport) int __cdecl FakeServersPingRequests(std::uint32_t ip,std::uint16_t port) { return ping_requests[(static_cast<std::uint64_t>(ip)<<16)|port]; }
__declspec(dllexport) int __cdecl FakeServersPending() { return static_cast<int>(queries.size()); }
__declspec(dllexport) int __cdecl FakeServersMaxPending() { return max_queries; }
__declspec(dllexport) int __cdecl FakeServersCancelled() { return cancelled; }
__declspec(dllexport) bool __cdecl FakeServersValid() { return filters_ok && ports_ok; }
__declspec(dllexport) void __cdecl FakeServersPump() {
    if (scenario == 1) return;
    for (auto& pair : lists) if (pair.second.pending) {
        pair.second.pending = false;
        for (int i = 0; i < 7; ++i) {
            if (scenario == 2) pair.second.callback->ServerFailedToRespond(pair.first, i);
            else pair.second.callback->ServerResponded(pair.first, i);
        }
        pair.second.callback->RefreshComplete(pair.first, 0);
    }
    auto ready = std::move(queries); queries.clear();
    for (const auto& pair : ready) {
        const auto& q = pair.second;
        if (!q.kind) {
            auto* response=static_cast<ServerPingResponse*>(q.callback);
            if(scenario==3) response->ServerFailedToRespond();
            else {
                auto s=item(static_cast<int>(q.ip-0x7f000001)); s.ping+=10;
                s.connection_port=q.port==27016?27015:q.port; s.query_port=q.port;
                response->ServerResponded(s);
            }
        }
        else if (q.kind == 1) {
            auto* c = static_cast<ServerRulesResponse*>(q.callback); c->RulesResponded("mp_gamemode","coop"); c->RulesResponded("z_difficulty","hard"); c->RulesRefreshComplete();
        } else { auto* c = static_cast<ServerPlayersResponse*>(q.callback); c->AddPlayerToList("测试玩家", 12, 30); c->PlayersRefreshComplete(); }
    }
}
}
