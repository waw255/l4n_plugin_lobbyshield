#pragma once
#include "server/server_group.h"
#include <memory>

namespace lobbyscreening {

// Minimal SteamMatchMakingServers002 ABI. CSteamID itself is packed to one byte
// in Valve's public header; its offset in gameserveritem_t is therefore 364.
#pragma pack(push, 4)
struct SteamServerItem {
    std::uint16_t connection_port = 0, query_port = 0;
    std::uint32_t ip = 0;
    int ping = -1;
    bool responded = false, no_refresh = false;
    char directory[32]{}, map[32]{}, description[64]{};
    std::uint32_t app_id = 550;
    int players = 0, capacity = 0, bots = 0;
    bool password = false, secure = false;
    std::uint32_t last_played = 0;
    int version = 0;
    char name[64]{}, tags[128]{};
    std::uint64_t steam_id = 0;
};
#pragma pack(pop)
static_assert(offsetof(SteamServerItem, app_id) == 144 && offsetof(SteamServerItem, name) == 172 &&
    offsetof(SteamServerItem, tags) == 236 && offsetof(SteamServerItem, steam_id) == 364 && sizeof(SteamServerItem) == 372, "Steam server ABI mismatch");
struct SteamServerFilter { char key[256]{}, value[256]{}; };
class ServerListResponse {
public:
    virtual void ServerResponded(void* request, int index) = 0;
    virtual void ServerFailedToRespond(void* request, int index) = 0;
    virtual void RefreshComplete(void* request, int result) = 0;
};
class ServerPingResponse {
public:
    virtual void ServerResponded(SteamServerItem& server) = 0;
    virtual void ServerFailedToRespond() = 0;
};
class ServerRulesResponse {
public:
    virtual void RulesResponded(const char* name, const char* value) = 0;
    virtual void RulesFailedToRespond() = 0;
    virtual void RulesRefreshComplete() = 0;
};
class ServerPlayersResponse {
public:
    virtual void AddPlayerToList(const char* name, int score, float seconds) = 0;
    virtual void PlayersFailedToRespond() = 0;
    virtual void PlayersRefreshComplete() = 0;
};

// 四种服务器来源共用缓存；批量搜索/刷新由用户启动，新收藏和入服历史只刷新一次。
// tick 消费回调并推进限量请求，checkpoint 将快照交给后台存储队列。
class ServerGroupService {
public:
    using Clock = std::uint64_t (*)();
    explicit ServerGroupService(std::filesystem::path directory = {}, Clock clock = nullptr);
    ~ServerGroupService();
    void initialize();
    bool search(ServerSource source = ServerSource::Group);
    void stop_search();
    bool refresh(const std::vector<std::uint64_t>& ordered, bool details = false);
    void stop_refresh();
    void tick();
    void checkpoint();
    bool clear(ServerSource source = ServerSource::Group);
    bool undo_clear();
    bool clear_pending() const;
    std::uint64_t clear_remaining_ms() const;
    void save_filters(ServerSource source = ServerSource::Group);
    std::optional<std::uint64_t> add_favorite(const std::string& address);
    bool set_favorite(std::uint64_t key, bool enabled);
    void record_played(std::uint32_t ip, std::uint16_t port, const std::string& map);
    ServerSource search_source() const;
    bool searching() const;
    bool refreshing() const;
    bool busy() const { return searching() || refreshing(); }
    std::size_t refresh_done() const;
    std::size_t refresh_total() const;
    std::uint64_t revision() const;
    const std::map<std::uint64_t, GroupServer>& records() const;
    GroupFilters& filters(ServerSource source = ServerSource::Group);
    const std::string& status() const;
private:
    struct State;
    std::unique_ptr<State> state_;
};
ServerGroupService& server_groups();
}
