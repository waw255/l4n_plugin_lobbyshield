#include "steam/steam_server_api.h"
#include "storage/server_database.h"
#include "steam/steam.h"
#include <algorithm>
#include <cmath>
#include <deque>
#include <mutex>
#include <set>
#include <windows.h>
#include <array>
#include <ctime>

namespace lobbyscreening {
namespace {
std::uint64_t milliseconds() { return GetTickCount64(); }
std::string bounded(const char* text, std::size_t limit) { if (!text) return {}; return std::string(text, strnlen_s(text, limit)); }
GroupServer convert(const SteamServerItem& item) {
    GroupServer server;
    server.sources=0;
    server.ip = item.ip; server.port = item.connection_port; server.query_port = item.query_port;
    server.steam_id = item.steam_id; server.name = bounded(item.name, sizeof(item.name)); server.map = bounded(item.map, sizeof(item.map));
    server.display_name=server_display_name(server.name);
    server.description = bounded(item.description, sizeof(item.description)); server.tags = bounded(item.tags, sizeof(item.tags));
    server.directory = bounded(item.directory, sizeof(item.directory)); server.app_id = item.app_id; server.last_played = item.last_played; server.no_refresh = item.no_refresh;
    server.players = item.players; server.capacity = item.capacity; server.bots = item.bots; server.version = item.version;
    server.ping = item.responded && item.ping >= 0 ? item.ping : -1; server.responded = item.responded;
    server.password = item.password; server.secure = item.secure; server.refreshed = now_timestamp();
    infer_server_gameplay(server); return server;
}
struct Api {
    using Interface = void* (__cdecl*)();
    Interface get_servers = nullptr, get_friends = nullptr, get_user = nullptr, get_utils = nullptr;
    bool (__cdecl* logged_on)(void*) = nullptr;
    std::uint32_t (__cdecl* app_id)(void*) = nullptr;
    int (__cdecl* clan_count)(void*) = nullptr;
    std::uint64_t (__cdecl* clan_index)(void*, int) = nullptr;
    void* (__cdecl* request)(void*, std::uint32_t, SteamServerFilter**, std::uint32_t, ServerListResponse*) = nullptr;
    SteamServerItem* (__cdecl* detail)(void*, void*, int) = nullptr;
    void (__cdecl* cancel_list)(void*, void*) = nullptr;
    void (__cdecl* release)(void*, void*) = nullptr;
    int (__cdecl* ping)(void*, std::uint32_t, std::uint16_t, ServerPingResponse*) = nullptr;
    int (__cdecl* rules)(void*, std::uint32_t, std::uint16_t, ServerRulesResponse*) = nullptr;
    int (__cdecl* players)(void*, std::uint32_t, std::uint16_t, ServerPlayersResponse*) = nullptr;
    void (__cdecl* cancel_query)(void*, int) = nullptr;
    Interface get_matchmaking = nullptr;
    int (__cdecl* add_favorite)(void*, std::uint32_t, std::uint32_t, std::uint16_t, std::uint16_t, std::uint32_t, std::uint32_t) = nullptr;
    bool (__cdecl* remove_favorite)(void*, std::uint32_t, std::uint32_t, std::uint16_t, std::uint16_t, std::uint32_t) = nullptr;
    void* instance = nullptr;
    bool load(std::string& error) {
        const auto module = GetModuleHandleW(L"steam_api.dll");
        if (!module) { error = "Steam 接口尚未加载。"; return false; }
#define RESOLVE(member, name) member = reinterpret_cast<decltype(member)>(GetProcAddress(module, name)); if (!member) { error = std::string("缺少 Steam 接口：") + name; return false; }
        RESOLVE(get_servers, "SteamAPI_SteamMatchmakingServers_v002")
        RESOLVE(get_friends, "SteamAPI_SteamFriends_v017")
        RESOLVE(get_user, "SteamAPI_SteamUser_v021")
        RESOLVE(get_utils, "SteamAPI_SteamUtils_v010")
        RESOLVE(logged_on, "SteamAPI_ISteamUser_BLoggedOn")
        RESOLVE(app_id, "SteamAPI_ISteamUtils_GetAppID")
        RESOLVE(clan_count, "SteamAPI_ISteamFriends_GetClanCount")
        RESOLVE(clan_index, "SteamAPI_ISteamFriends_GetClanByIndex")
        RESOLVE(request, "SteamAPI_ISteamMatchmakingServers_RequestInternetServerList")
        RESOLVE(detail, "SteamAPI_ISteamMatchmakingServers_GetServerDetails")
        RESOLVE(cancel_list, "SteamAPI_ISteamMatchmakingServers_CancelQuery")
        RESOLVE(release, "SteamAPI_ISteamMatchmakingServers_ReleaseRequest")
        RESOLVE(ping, "SteamAPI_ISteamMatchmakingServers_PingServer")
        RESOLVE(rules, "SteamAPI_ISteamMatchmakingServers_ServerRules")
        RESOLVE(players, "SteamAPI_ISteamMatchmakingServers_PlayerDetails")
        RESOLVE(cancel_query, "SteamAPI_ISteamMatchmakingServers_CancelServerQuery")
        RESOLVE(get_matchmaking, "SteamAPI_SteamMatchmaking_v009")
        RESOLVE(add_favorite, "SteamAPI_ISteamMatchmaking_AddFavoriteGame")
        RESOLVE(remove_favorite, "SteamAPI_ISteamMatchmaking_RemoveFavoriteGame")
#undef RESOLVE
        instance = get_servers(); void* user = get_user(); void* utils = get_utils();
        if (!instance || !get_friends() || !user || !utils || app_id(utils) != 550 || !logged_on(user)) { error = "等待已登录的求生之路 Steam 会话。"; return false; }
        return true;
    }
};
}
struct ServerGroupService::State {
    enum class Kind { List, ListDone, Ping, Rule, RuleDone, Player, PlayerDone };
    struct Event {
        Kind kind = Kind::List;
        std::uint64_t generation = 0, token = 0, key = 0;
        bool failed = false;
        GroupServer server;
        std::string name, value;
        int score = 0; float seconds = 0;
    };
    struct List final : ServerListResponse {
        State* owner; std::uint64_t generation; ServerSource source;
        List(State* state, std::uint64_t id, ServerSource origin) : owner(state), generation(id), source(origin) {}
        void item(void* request, int index, bool failed) {
            if (index < 0 || index > 100000) return;
            auto* raw = owner->api.detail(owner->api.instance, request, index);
            if (!raw || raw->app_id != 550) return;
            Event e; e.generation = generation; e.failed = failed; e.server = convert(*raw); e.server.sources=server_source_bit(source);
            if (failed) e.server.responded = false;
            owner->post(std::move(e));
        }
        void ServerResponded(void* request, int index) override { item(request, index, false); }
        void ServerFailedToRespond(void* request, int index) override { item(request, index, true); }
        void RefreshComplete(void*, int) override { Event e; e.kind = Kind::ListDone; e.generation = generation; owner->post(std::move(e)); }
    };
    struct Sink {
        State* owner; std::uint64_t generation, token, key;
        Sink(State* state, std::uint64_t gen, std::uint64_t id, std::uint64_t server) : owner(state), generation(gen), token(id), key(server) {}
        Event event(Kind kind, bool failed = false) const { Event e; e.kind = kind; e.generation = generation; e.token = token; e.key = key; e.failed = failed; return e; }
    };
    struct Ping final : ServerPingResponse, Sink {
        using Sink::Sink;
        void ServerResponded(SteamServerItem& raw) override { auto e = event(Kind::Ping); e.server = convert(raw); owner->post(std::move(e)); }
        void ServerFailedToRespond() override { owner->post(event(Kind::Ping, true)); }
    };
    struct Rules final : ServerRulesResponse, Sink {
        using Sink::Sink;
        void RulesResponded(const char* name, const char* value) override { auto e = event(Kind::Rule); e.name = bounded(name, 256); e.value = bounded(value, 8192); owner->post(std::move(e)); }
        void RulesFailedToRespond() override { owner->post(event(Kind::RuleDone, true)); }
        void RulesRefreshComplete() override { owner->post(event(Kind::RuleDone)); }
    };
    struct Players final : ServerPlayersResponse, Sink {
        using Sink::Sink;
        void AddPlayerToList(const char* name, int score, float seconds) override { auto e = event(Kind::Player); e.name = bounded(name, 8192); e.score = score; e.seconds = seconds; owner->post(std::move(e)); }
        void PlayersFailedToRespond() override { owner->post(event(Kind::PlayerDone, true)); }
        void PlayersRefreshComplete() override { owner->post(event(Kind::PlayerDone)); }
    };
    struct Job {
        std::uint64_t key, token, started;
        int ping = -1, rules = -1, players = -1;
        bool ping_done = false, rules_done = true, players_done = true;
        std::unique_ptr<Ping> ping_sink;
        std::unique_ptr<Rules> rules_sink;
        std::unique_ptr<Players> players_sink;
        std::map<std::string, std::string> rule_values;
        std::vector<ServerPlayer> player_values;
        bool done() const { return ping_done && rules_done && players_done; }
    };
    struct RefreshRequest { std::uint64_t key; bool details=false; };
    Api api;
    Clock clock;
    std::filesystem::path directory;
    bool initialized = false, searching = false, list_done = false, refreshing = false, dirty = false;
    std::uint64_t list_generation = 0, refresh_generation = 0, next_token = 0, revision = 0, list_started = 0, next_list = 0, next_refresh = 0, next_save = 0;
    void* list_request = nullptr;
    std::unique_ptr<List> list_sink;
    std::deque<std::string> group_batches;
    std::deque<RefreshRequest> refresh_queue;
    std::map<std::uint64_t, std::unique_ptr<Job>> jobs;
    std::size_t refresh_done = 0, refresh_total = 0;
    std::map<std::uint64_t, GroupServer> records;
    std::map<std::uint64_t, GroupServer> cleared_favorites;
    std::uint64_t clear_deadline = 0, clear_retry = 0;
    std::array<GroupFilters,4> filters;
    ServerSource source=ServerSource::Group;
    InstalledMaps inventory;
    bool maps_indexed = false;
    std::map<std::string, std::pair<CampaignType, InstallState>> map_index;
    std::string status = "点击搜索服务器获取列表。";
    std::mutex mutex;
    std::recursive_mutex state_mutex;
    std::deque<Event> events;
    State(std::filesystem::path path, Clock timer) : clock(timer ? timer : milliseconds), directory(std::move(path)) {
        for(auto index:{2,3}) { filters[index].use_keywords=false; filters[index].use_ips=false; }
    }
    std::filesystem::path filter_path(ServerSource origin) const {
        static const wchar_t* names[]={L"filters.json",L"internet-filters.json",L"history-filters.json",L"favorites-filters.json"};
        return directory/names[static_cast<unsigned>(origin)];
    }
    void post(Event e) { std::lock_guard<std::mutex> lock(mutex); if (events.size() < 16000) events.push_back(std::move(e)); }
    void changed() { ++revision; dirty = true; }
    std::size_t reserved_size() const {
        std::size_t missing=0; for(const auto& item:cleared_favorites) missing+=!records.count(item.first);
        return records.size()+missing;
    }
    GroupServer* ensure_record(std::uint32_t ip,std::uint16_t port) {
        const auto key=(static_cast<std::uint64_t>(ip)<<16)|port;
        auto found=records.find(key);
        if(found!=records.end()) return &found->second;
        if(!cleared_favorites.count(key) && reserved_size()>=5000) {
            std::set<std::uint64_t> queried;
            for(const auto& request:refresh_queue) queried.insert(request.key);
            for(const auto& job:jobs) queried.insert(job.first);
            const auto expired=std::find_if(records.begin(),records.end(),[&](const auto& item) {
                return !item.second.favorite && item.second.played_at.empty() && !cleared_favorites.count(item.first) && !queried.count(item.first);
            });
            if(expired==records.end()) return nullptr;
            records.erase(expired);
        }
        GroupServer entry; entry.ip=ip; entry.port=entry.query_port=port; entry.sources=0;
        return &records.emplace(key,std::move(entry)).first->second;
    }
    void queue_refresh(std::uint64_t key) {
        // One-off requests join the existing bounded worker. They do not cancel
        // a user's batch or start a permanent refresh loop during gameplay.
        if(jobs.count(key)) return;
        const auto queued=std::find_if(refresh_queue.begin(),refresh_queue.end(),[&](const auto& request) { return request.key==key; });
        if(queued!=refresh_queue.end()) {
            const auto request=*queued; refresh_queue.erase(queued); refresh_queue.push_front(request); return;
        }
        if(!refreshing) { refresh_done=refresh_total=0; next_refresh=0; }
        refresh_queue.push_front({key,false}); ++refresh_total; refreshing=true;
    }
    void merge(GroupServer server) {
        if (!server.ip || !server.port || (!records.count(server.key()) && !cleared_favorites.count(server.key()) && reserved_size() >= 5000)) return;
        const auto found = records.find(server.key());
        if (found != records.end()) {
            server.sources |= found->second.sources;
            server.favorite=found->second.favorite; server.played_at=found->second.played_at;
            if(!server.played_at.empty()) server.last_played=found->second.last_played;
            if (!server.responded) {
                auto& previous = found->second; previous.sources=server.sources;
                previous.ping = -1; previous.responded = false; previous.refreshed = server.refreshed;
                previous.error = "服务器未回应，保留上次信息。"; changed(); return;
            }
            if (server.map == found->second.map && server.tags == found->second.tags) {
                server.rules = std::move(found->second.rules); server.player_list = std::move(found->second.player_list);
                server.rules_known = found->second.rules_known; server.players_known = found->second.players_known;
                server.rules_refreshed = found->second.rules_refreshed; server.players_refreshed = found->second.players_refreshed;
            }
            server.map_type = found->second.map == server.map ? found->second.map_type : CampaignType::Unknown;
            server.installed = found->second.map == server.map ? found->second.installed : InstallState::Unknown;
        }
        infer_server_gameplay(server);
        if (maps_indexed) classify(server);
        records[server.key()] = std::move(server); changed();
    }
    void classify(GroupServer& server) {
        const auto found = map_index.find(normalize_mission(server.map));
        server.map_type = found != map_index.end() ? found->second.first : server.map.empty() ? CampaignType::Unknown : CampaignType::Addon;
        server.installed = found != map_index.end() ? found->second.second : inventory.complete() && !server.map.empty() ? InstallState::NotInstalled : InstallState::Unknown;
    }
    void release_list(bool cancel) {
        if (list_request) { if (cancel) api.cancel_list(api.instance, list_request); api.release(api.instance, list_request); }
        list_request = nullptr; list_sink.reset(); list_done = false;
    }
    void cancel_job(Job& job) {
        for (const auto id : {job.ping, job.rules, job.players}) if (id != -1) api.cancel_query(api.instance, id);
        job.ping = job.rules = job.players = -1;
    }
    bool save(SaveMode mode=SaveMode::Deferred) {
        if(!dirty || directory.empty()) return true;
        std::string error;
        if(save_group_servers(server_database_path(directory),records,error,mode)) { dirty=false; return true; }
        status=error; return false;
    }
    std::filesystem::path clear_path() const {
        const auto root=directory.filename()==L"server"?directory.parent_path().parent_path():directory;
        return root/L"temp"/L"favorites-clear.sqlite3";
    }
    bool restore_favorites(const std::map<std::uint64_t,GroupServer>& snapshot) {
        for(const auto& [key,original]:snapshot) {
            auto found=records.find(key);
            if(found==records.end()) {
                if(records.size()>=5000) {
                    const auto victim=std::find_if(records.begin(),records.end(),[&](const auto& item) { return !item.second.favorite && item.second.played_at.empty() && !snapshot.count(item.first); });
                    if(victim==records.end()) { status="服务器记录已满，收藏夹暂存仍保留。"; return false; }
                    records.erase(victim);
                }
                auto restored=original; restored.sources=server_source_bit(ServerSource::Favorites); restored.played_at.clear();
                found=records.emplace(key,std::move(restored)).first;
            }
            found->second.sources|=server_source_bit(ServerSource::Favorites); found->second.favorite=true;
        }
        return true;
    }
    void recover_favorites() {
        if(directory.empty()) return;
        std::error_code ec; const auto path=clear_path();
        if(!std::filesystem::exists(path,ec)) return;
        std::map<std::uint64_t,GroupServer> snapshot; std::string error;
        if(!load_group_servers(path,snapshot,error)) { status="收藏夹暂存读取失败："+error; return; }
        const auto master=server_database_path(directory);
        if(std::filesystem::exists(master,ec)) {
            std::map<std::uint64_t,GroupServer> saved;
            if(!load_group_servers(master,saved,error)) { status="服务器数据库读取失败，收藏夹暂存仍保留。"; return; }
            records=std::move(saved);
        }
        const auto previous=records;
        if(!restore_favorites(snapshot)) { records=previous; return; }
        changed();
        if(save(SaveMode::Immediate)) { std::filesystem::remove(path,ec); status="已还原上次未完成清除的收藏夹。"; }
    }
};
ServerGroupService::ServerGroupService(std::filesystem::path directory, Clock clock) : state_(std::make_unique<State>(std::move(directory), clock)) {}
ServerGroupService::~ServerGroupService() {
    stop_search(); stop_refresh(); state_->save();
    if(!state_->directory.empty()) { std::string error; flush_storage(error,server_database_path(state_->directory)); for(int i=0;i<4;++i) flush_storage(error,state_->filter_path(static_cast<ServerSource>(i))); }
}
void ServerGroupService::initialize() {
    std::lock_guard<std::recursive_mutex> guard(state_->state_mutex);
    auto& s = *state_; if (s.initialized) return; s.initialized = true;
    if (s.directory.empty()) {
        std::string error; if(!prepare_storage(error)) { s.status=error; return; }
        const auto plugins = plugin_directory(); if (!plugins.empty()) s.directory = std::filesystem::path(plugins) / L"LobbyScreening" / L"user" / L"server";
    }
    if (!s.directory.empty()) { std::string error; for(int i=0;i<4;++i) load_group_filters(s.filter_path(static_cast<ServerSource>(i)),s.filters[i],error); load_group_servers(server_database_path(s.directory), s.records, error); ++s.revision; }
    s.recover_favorites();
    controller().scan_installed_maps(); s.inventory = controller().map_inventory();
}
bool ServerGroupService::search(ServerSource source) {
    std::lock_guard<std::recursive_mutex> guard(state_->state_mutex);
    initialize(); auto& s = *state_; stop_search(); s.source=source;
    if(source==ServerSource::History || source==ServerSource::Favorites) {
        std::vector<std::uint64_t> keys;
        for(const auto& entry:s.records) if(entry.second.sources & server_source_bit(source)) keys.push_back(entry.first);
        return refresh(keys);
    }
    if (!s.api.load(s.status)) return false;
    if(source==ServerSource::Internet) {
        s.group_batches.emplace_back(); ++s.list_generation; s.searching=true; s.next_list=0;
        s.status="正在搜索互联网服务器。"; return true;
    }
    void* friends = s.api.get_friends();
    const int count = (std::clamp)(s.api.clan_count(friends), 0, 5000);
    std::vector<std::uint32_t> groups;
    for (int index = 0; index < count; ++index) groups.push_back(static_cast<std::uint32_t>(s.api.clan_index(friends, index)));
    const auto batches = group_query_batches(groups); s.group_batches.assign(batches.begin(), batches.end());
    if (s.group_batches.empty()) { s.status = "Steam 未返回已加入的组，请先检查 Steam 组成员状态。"; return false; }
    ++s.list_generation; s.searching = true; s.next_list = 0;
    s.status = "正在按已加入的 Steam 组搜索服务器。"; return true;
}
void ServerGroupService::stop_search() {
    std::lock_guard<std::recursive_mutex> guard(state_->state_mutex); auto& s = *state_; ++s.list_generation; s.searching = false; s.group_batches.clear(); s.release_list(true); }
bool ServerGroupService::refresh(const std::vector<std::uint64_t>& ordered, bool details) {
    std::lock_guard<std::recursive_mutex> guard(state_->state_mutex);
    initialize(); auto& s = *state_; stop_refresh();
    if (!s.api.load(s.status)) return false;
    std::set<std::uint64_t> unique;
    for (const auto id : ordered) if (s.records.count(id) && unique.insert(id).second) s.refresh_queue.push_back({id,details});
    s.refresh_done = 0; s.refresh_total = s.refresh_queue.size();
    s.refreshing = !s.refresh_queue.empty(); s.next_refresh = 0;
    s.status = s.refreshing ? "正在分批刷新服务器，每批最多 4 台。" : "没有可刷新的服务器。"; return s.refreshing;
}
void ServerGroupService::stop_refresh() {
    std::lock_guard<std::recursive_mutex> guard(state_->state_mutex); auto& s = *state_; ++s.refresh_generation; s.refreshing = false; s.refresh_queue.clear(); for (auto& entry : s.jobs) s.cancel_job(*entry.second); s.jobs.clear(); }
bool ServerGroupService::clear(ServerSource source) {
    std::lock_guard<std::recursive_mutex> guard(state_->state_mutex);
    initialize(); stop_search(); stop_refresh(); auto& s=*state_;
    if(source==ServerSource::Favorites) {
        if(s.clear_deadline) return false;
        std::map<std::uint64_t,GroupServer> snapshot;
        for(const auto& [key,server]:s.records) if(server.sources & server_source_bit(source)) snapshot.emplace(key,server);
        if(snapshot.empty()) { s.status="收藏夹已经为空。"; return false; }
        std::string error;
        if(!save_group_servers(s.clear_path(),snapshot,error,SaveMode::Immediate)) { s.status="收藏夹暂存失败："+error; return false; }
        s.cleared_favorites=std::move(snapshot);
    }
    for(auto it=s.records.begin();it!=s.records.end();) {
        it->second.sources &= ~server_source_bit(source);
        if(source==ServerSource::History) it->second.played_at.clear();
        if(source==ServerSource::Favorites) it->second.favorite=false;
        if(!it->second.sources) it=s.records.erase(it); else ++it;
    }
    s.changed();
    if(!s.save(SaveMode::Immediate)) {
        if(source==ServerSource::Favorites) { s.restore_favorites(s.cleared_favorites); s.changed(); s.cleared_favorites.clear(); }
        return false;
    }
    if(source==ServerSource::Favorites) {
        s.clear_deadline=s.clock()+30000; s.clear_retry=0;
        s.status="收藏夹已暂存，30 秒内可以还原。";
    } else s.status="当前标签的服务器列表已清除。";
    return true;
}
bool ServerGroupService::undo_clear() {
    std::lock_guard<std::recursive_mutex> guard(state_->state_mutex); auto& s=*state_;
    if(!s.clear_deadline || (s.clock()>=s.clear_deadline && !s.clear_retry)) return false;
    const auto previous=s.records;
    if(!s.restore_favorites(s.cleared_favorites)) { s.records=previous; return false; }
    s.changed();
    if(!s.save(SaveMode::Immediate)) { s.records=previous; s.changed(); return false; }
    std::error_code error; std::filesystem::remove(s.clear_path(),error);
    s.clear_deadline=s.clear_retry=0; s.cleared_favorites.clear();
    s.status=error?"收藏夹已还原，暂存文件未能清理。":"收藏夹已还原。";
    return true;
}
bool ServerGroupService::clear_pending() const { return state_->clear_deadline!=0; }
std::uint64_t ServerGroupService::clear_remaining_ms() const {
    const auto now=state_->clock(); return state_->clear_deadline>now?state_->clear_deadline-now:0;
}
void ServerGroupService::save_filters(ServerSource source) {
    std::lock_guard<std::recursive_mutex> guard(state_->state_mutex); initialize(); auto& s = *state_; if (s.directory.empty()) return; std::string error; if (!save_group_filters(s.filter_path(source), s.filters[static_cast<unsigned>(source)], error,SaveMode::Deferred)) s.status = error; }
std::optional<std::uint64_t> ServerGroupService::add_favorite(const std::string& address) {
    std::lock_guard<std::recursive_mutex> guard(state_->state_mutex);
    initialize(); auto& s=*state_;
    const auto first=address.find_first_not_of(" \t\r\n"),last=address.find_last_not_of(" \t\r\n");
    std::uint32_t ip=0; std::uint16_t port=0;
    if(first==std::string::npos || !parse_ipv4_endpoint(address.substr(first,last-first+1),ip,port)) {
        s.status="地址格式无效，请输入 IP:端口。"; return {};
    }
    auto* server=s.ensure_record(ip,port);
    if(!server) { s.status="服务器记录已满，无法添加新的收藏。"; return {}; }
    const auto key=server->key();
    const bool already=server->favorite;
    if(!set_favorite(key,true)) return {};
    std::string error;
    if(s.api.load(error)) { s.queue_refresh(key); s.status=already?"已在收藏夹，正在刷新服务器。":"已收藏，正在刷新服务器。"; }
    else s.status="已收藏，Steam 查询暂不可用，可稍后手动刷新。";
    return key;
}
bool ServerGroupService::set_favorite(std::uint64_t key,bool enabled) {
    std::lock_guard<std::recursive_mutex> guard(state_->state_mutex);
    initialize(); auto& s=*state_; const auto found=s.records.find(key); if(found==s.records.end()) return false;
    auto& server=found->second;
    if(server.favorite==enabled) return true;
    std::string error;
    if(s.api.load(error)) if(void* mm=s.api.get_matchmaking()) {
        if(enabled) s.api.add_favorite(mm,550,server.ip,server.port,server.query_port?server.query_port:server.port,1,static_cast<std::uint32_t>(std::time(nullptr)));
        else s.api.remove_favorite(mm,550,server.ip,server.port,server.query_port?server.query_port:server.port,1);
    }
    server.favorite=enabled;
    if(enabled) server.sources|=server_source_bit(ServerSource::Favorites); else server.sources&=~server_source_bit(ServerSource::Favorites);
    s.changed(); s.save(); s.status=enabled?"已收藏服务器。":"已取消收藏。"; return true;
}
void ServerGroupService::record_played(std::uint32_t ip,std::uint16_t port,const std::string& map) {
    std::lock_guard<std::recursive_mutex> guard(state_->state_mutex);
    if(!ip || !port) return;
    initialize(); auto& s=*state_; auto* entry=s.ensure_record(ip,port);
    if(!entry) { s.status="服务器记录已满，无法添加新的游玩历史。"; return; }
    auto& server=*entry; server.sources|=server_source_bit(ServerSource::History); server.played_at=now_timestamp();
    server.last_played=static_cast<std::uint32_t>(std::time(nullptr));
    if(!map.empty()) {
        const auto actual=std::filesystem::u8path(map).stem().u8string();
        if(actual!=server.map) { server.map=actual; server.rules.clear(); server.player_list.clear(); server.rules_known=server.players_known=false; server.rules_refreshed.clear(); server.players_refreshed.clear(); }
        if(s.maps_indexed) s.classify(server);
    }
    std::string error;
    if(s.api.load(error)) {
        if(void* mm=s.api.get_matchmaking()) s.api.add_favorite(mm,550,ip,port,server.query_port?server.query_port:port,2,server.last_played);
        s.queue_refresh(server.key());
    }
    s.changed(); s.save();
}
ServerSource ServerGroupService::search_source() const { return state_->source; }
void ServerGroupService::checkpoint() {
    std::lock_guard<std::recursive_mutex> guard(state_->state_mutex); if(state_->initialized) state_->save(); }
void ServerGroupService::tick() {
    std::lock_guard<std::recursive_mutex> guard(state_->state_mutex);
    auto& s = *state_; if (!s.initialized) return; const auto now = s.clock();
    if(s.clear_deadline && now>=s.clear_deadline && now>=s.clear_retry) {
        std::error_code error; std::filesystem::remove(s.clear_path(),error);
        if(error) { s.clear_retry=now+5000; s.status="暂存删除失败，仍可还原收藏夹。"; }
        else { s.clear_deadline=s.clear_retry=0; s.cleared_favorites.clear(); s.status="收藏夹暂存已删除。"; }
    }
    if (!s.maps_indexed && s.inventory.finished()) {
        for (const auto& info : s.inventory.addon_campaigns()) for (const auto& mode : info.chapters) for (const auto& chapter : mode.second)
            s.map_index[normalize_mission(chapter.map)] = {CampaignType::Addon, InstallState::Installed};
        for (const auto& info : s.inventory.official_campaigns()) for (const auto& mode : info.chapters) for (const auto& chapter : mode.second)
            s.map_index[normalize_mission(chapter.map)] = {CampaignType::Official, InstallState::Installed};
        s.maps_indexed = true; for (auto& record : s.records) s.classify(record.second); ++s.revision;
    }
    std::deque<State::Event> events; { std::lock_guard<std::mutex> lock(s.mutex); events.swap(s.events); }
    for (auto& e : events) {
        if (e.kind == State::Kind::List || e.kind == State::Kind::ListDone) {
            if (e.generation != s.list_generation) continue;
            if (e.kind == State::Kind::List) s.merge(std::move(e.server)); else s.list_done = true;
            continue;
        }
        const auto found = s.jobs.find(e.key);
        if (e.generation != s.refresh_generation || found == s.jobs.end() || found->second->token != e.token) continue;
        auto& job = *found->second; auto& server = s.records[e.key];
        switch (e.kind) {
        case State::Kind::Ping:
            job.ping_done = true; job.ping = -1;
            if (!e.failed && e.server.ip == server.ip && e.server.port == server.port) s.merge(std::move(e.server));
            else { server.ping = -1; server.responded = false; server.refreshed = now_timestamp(); server.error = "服务器未回应，保留上次信息。"; s.changed(); }
            break;
        case State::Kind::Rule:
            if (job.rule_values.size() < 1024 && !e.name.empty() && e.name.size() < 256 && e.value.size() < 8192) job.rule_values[e.name] = e.value; break;
        case State::Kind::RuleDone:
            job.rules_done = true; job.rules = -1;
            if (!e.failed) { server.rules = std::move(job.rule_values); server.rules_known = true; server.rules_refreshed = now_timestamp(); infer_server_gameplay(server); s.changed(); }
            else server.error = "规则查询未回应，保留上次数据。"; break;
        case State::Kind::Player:
            if (job.player_values.size() < 256 && std::isfinite(e.seconds) && e.seconds >= 0) job.player_values.push_back({std::move(e.name), e.score, e.seconds}); break;
        case State::Kind::PlayerDone:
            job.players_done = true; job.players = -1;
            if (!e.failed) { server.player_list = std::move(job.player_values); server.players_known = true; server.players_refreshed = now_timestamp(); s.changed(); }
            else server.error = "玩家查询未回应，保留上次数据。"; break;
        default: break;
        }
    }
    if (s.list_request && (s.list_done || timed_out(s.list_started, now, 35000))) {
        s.release_list(!s.list_done); s.next_list = now + 250;
    }
    if (s.searching && !s.list_request && now >= s.next_list) {
        if (s.group_batches.empty()) { s.searching = false; s.status = "搜索完成，保留 " + std::to_string(s.records.size()) + " 台服务器。"; }
        else {
            SteamServerFilter filters[2]; strcpy_s(filters[0].key, "gamedir"); strcpy_s(filters[0].value, "left4dead2");
            const auto group=s.group_batches.front(); s.group_batches.pop_front();
            if(!group.empty()) { strcpy_s(filters[1].key, "gamedataor"); strcpy_s(filters[1].value,group.c_str()); }
            auto* pointer = filters; s.list_sink = std::make_unique<State::List>(&s, s.list_generation,s.source);
            s.list_started = now; s.list_request = s.api.request(s.api.instance, 550, &pointer, group.empty()?1:2, s.list_sink.get());
            if (!s.list_request) { s.list_sink.reset(); s.searching = false; s.status = "Steam 未接受服务器查询。"; }
        }
    }
    for (auto it = s.jobs.begin(); it != s.jobs.end();) {
        auto& job = *it->second;
        if (!job.done() && timed_out(job.started, now, 10000)) { s.cancel_job(job); s.records[it->first].error = "刷新超时，保留上次信息。"; job.ping_done = job.rules_done = job.players_done = true; }
        if (job.done()) { s.cancel_job(job); it = s.jobs.erase(it); ++s.refresh_done; } else ++it;
    }
    if (s.refreshing && now >= s.next_refresh) {
        while (s.jobs.size() < 4 && !s.refresh_queue.empty()) {
            const auto request=s.refresh_queue.front(); s.refresh_queue.pop_front(); const auto key=request.key;
            const auto found=s.records.find(key);
            if(found==s.records.end()) { ++s.refresh_done; continue; }
            auto& server=found->second; server.error.clear();
            auto job = std::make_unique<State::Job>(); job->key = key; job->token = ++s.next_token; job->started = now;
            job->ping_sink = std::make_unique<State::Ping>(&s, s.refresh_generation, job->token, key);
            job->ping = s.api.ping(s.api.instance, server.ip, server.query_port ? server.query_port : server.port, job->ping_sink.get());
            if (job->ping == -1) job->ping_done = true;
            if (request.details) {
                job->rules_sink = std::make_unique<State::Rules>(&s, s.refresh_generation, job->token, key);
                job->players_sink = std::make_unique<State::Players>(&s, s.refresh_generation, job->token, key);
                job->rules_done = job->players_done = false;
                job->rules = s.api.rules(s.api.instance, server.ip, server.query_port ? server.query_port : server.port, job->rules_sink.get());
                job->players = s.api.players(s.api.instance, server.ip, server.query_port ? server.query_port : server.port, job->players_sink.get());
                if (job->rules == -1) job->rules_done = true;
                if (job->players == -1) job->players_done = true;
            }
            s.jobs[key] = std::move(job);
        }
        s.next_refresh = now + 250;
        if (s.jobs.empty() && s.refresh_queue.empty()) { s.refreshing = false; s.status = "服务器刷新完成。"; }
    }
    if (s.dirty && now >= s.next_save) { s.save(); s.next_save = now + 2000; }
}
bool ServerGroupService::searching() const { return state_->searching; }
bool ServerGroupService::refreshing() const { return state_->refreshing; }
std::size_t ServerGroupService::refresh_done() const { return state_->refresh_done; }
std::size_t ServerGroupService::refresh_total() const { return state_->refresh_total; }
std::uint64_t ServerGroupService::revision() const { return state_->revision; }
const std::map<std::uint64_t, GroupServer>& ServerGroupService::records() const { return state_->records; }
GroupFilters& ServerGroupService::filters(ServerSource source) { initialize(); return state_->filters[static_cast<unsigned>(source)]; }
const std::string& ServerGroupService::status() const { return state_->status; }
// L4N has no unload callback. Keep live Steam callback sinks until process exit;
// static teardown must not invoke Steam after its client has shut down.
ServerGroupService& server_groups() { static auto* service = new ServerGroupService; return *service; }
}
