#pragma once
#include "core/core.h"
#include "maps/installed_maps.h"
#include "storage/storage.h"
#include "core/hosting.h"
#include <filesystem>

namespace lobbyscreening {

enum class ServerSource { Group, Internet, History, Favorites };
constexpr unsigned server_source_bit(ServerSource source) { return 1u << static_cast<unsigned>(source); }
const char* server_source_name(ServerSource source);
std::string server_display_name(const std::string& bytes);
std::string player_duration(double seconds);

struct ServerPlayer { std::string name; int score = 0; float seconds = 0; };
// IP + 连接端口是缓存唯一键；来源按位合并，收藏和游玩历史可同时存在。
// name 保留服务器原始字节，display_name 只用于界面显示。
struct GroupServer {
    std::uint32_t ip = 0;
    std::uint16_t port = 0, query_port = 0;
    std::uint64_t steam_id = 0;
    std::string name, map, description, directory, tags, mode, difficulty, refreshed, error;
    std::string display_name;
    std::string rules_refreshed, players_refreshed;
    std::uint32_t app_id = 550, last_played = 0;
    int ping = -1, players = 0, capacity = 0, bots = 0, version = 0;
    bool password = false, secure = false, responded = false, rules_known = false, players_known = false;
    bool no_refresh = false;
    unsigned sources = server_source_bit(ServerSource::Group);
    bool favorite = false;
    std::string played_at;
    CampaignType map_type = CampaignType::Unknown;
    InstallState installed = InstallState::Unknown;
    std::map<std::string, std::string> rules;
    std::vector<ServerPlayer> player_list;
    std::uint64_t key() const { return (static_cast<std::uint64_t>(ip) << 16) | port; }
    std::string address() const;
};
std::string server_display_name(const GroupServer& server);
struct GroupFilters {
    std::vector<std::string> keywords, ip_list;
    std::string mode, difficulty, name, map;
    bool whitelist = false, keyword_whitelist = true;
    bool use_keywords = true, use_ips = true;
    CampaignFilter map_filter = CampaignFilter::Any;
    bool operator==(const GroupFilters& other) const {
        return keywords == other.keywords && ip_list == other.ip_list && mode == other.mode && difficulty == other.difficulty &&
            name == other.name && map == other.map && whitelist == other.whitelist && keyword_whitelist == other.keyword_whitelist &&
            use_keywords == other.use_keywords && use_ips == other.use_ips && map_filter == other.map_filter;
    }
};
std::string serialize_group_servers(const std::map<std::uint64_t,GroupServer>& servers);
bool parse_group_servers(const std::string& content, std::map<std::uint64_t,GroupServer>& servers, std::string& error);
enum class ServerSortColumn { Name, Address, Map, Mode, Players, Ping, Refreshed, Favorite, Played };
void infer_server_gameplay(GroupServer& server);
void classify_server_map(GroupServer& server, const InstalledMaps& installed);
bool matches_server(const GroupServer& server, const GroupFilters& filters, const std::string& extra_search = {});
void sort_servers(std::vector<const GroupServer*>& servers, ServerSortColumn column, bool descending);
bool add_group_rule(std::vector<std::string>& rules, std::string value, bool ip, std::string& error);
std::vector<std::string> group_query_batches(const std::vector<std::uint32_t>& clan_ids);
bool save_group_filters(const std::filesystem::path& path, const GroupFilters& filters, std::string& error, SaveMode mode = SaveMode::Immediate);
bool load_group_filters(const std::filesystem::path& path, GroupFilters& filters, std::string& error);
bool save_group_servers(const std::filesystem::path& path, const std::map<std::uint64_t, GroupServer>& servers, std::string& error, SaveMode mode = SaveMode::Immediate);
bool load_group_servers(const std::filesystem::path& path, std::map<std::uint64_t, GroupServer>& servers, std::string& error);

struct HostStartPlan {
    HostProfile profile;
    bool native_start = false;
    std::vector<std::uint64_t> servers;
};
// Keep a loaded native server choice separate from the server-browser tab.
// A double-click explicitly selects a browser server and overrides that choice.
HostStartPlan plan_host_start(const HostProfile& profile, const std::vector<const GroupServer*>& rows, std::uint64_t preferred = 0);

}
