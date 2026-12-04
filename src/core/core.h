#pragma once
#include "core/time_format.h"
#include "storage/storage.h"
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace lobbyscreening {

enum class CampaignFilter { Any, Official, Addon, Installed, NotInstalled };
enum class InstallState { Unknown, Installed, NotInstalled };
enum class CampaignType { Unknown, Official, Addon };
enum class ServerAddressSource { Unknown, Steam, LobbyMetadata };

struct StringFilter {
    bool enabled = true;
    std::string key;
    std::string value;
    int comparison = 0;
    bool operator==(const StringFilter& other) const {
        return enabled == other.enabled && key == other.key && value == other.value && comparison == other.comparison;
    }
};

struct NumericalFilter {
    bool enabled = true;
    std::string key;
    int value = 0;
    int comparison = 0;
    bool operator==(const NumericalFilter& other) const {
        return enabled == other.enabled && key == other.key && value == other.value && comparison == other.comparison;
    }
};

// 一次搜索的条件快照。Steam 搜索条件与本地显示筛选分别保存，互不覆盖。
struct SearchOptions {
    std::string mode;
    std::string state;
    std::string difficulty;
    CampaignFilter campaign_filter = CampaignFilter::Any;
    int distance = 1;
    int result_limit = 50;
    int available_slots = 0;
    std::vector<StringFilter> string_filters;
    std::vector<NumericalFilter> numerical_filters;
    bool use_near = false;
    std::string near_key;
    int near_value = 0;
};

struct Query {
    std::string mode;
    std::string state;
    std::string difficulty;
    std::string campaign;
    std::string campaign_key = "Game:campaign";
    SearchOptions options;
    std::string key() const;
    std::string label() const;
};

struct Lobby {
    std::uint64_t id = 0;
    int members = 0;
    int limit = 0;
    bool server_available = false;
    std::uint32_t server_ip = 0;
    std::uint16_t server_port = 0;
    std::uint64_t server_id = 0;
    ServerAddressSource server_address_source = ServerAddressSource::Unknown;
    int metadata_errors = 0;
    InstallState install_state = InstallState::Unknown;
    std::vector<std::pair<std::string, std::string>> metadata;
    std::string value(const std::string& name) const;
};

struct Batch {
    Query query;
    std::string timestamp;
    std::string status;
    std::string error;
    unsigned int returned = 0;
    bool has_display_filter = false;
    SearchOptions display_options;
    bool hide_invalid_counts = false;
    std::string display_text;
    std::vector<Lobby> lobbies;
};

struct LobbyRecord {
    Lobby lobby;
    std::string first_seen;
    std::string last_seen;
    std::size_t observations = 0;
    std::uint64_t search_order = 0;
};

enum class LobbySortColumn { Id, Campaign, State, Difficulty, Players, Server };

struct LobbyListRow {
    std::uint64_t id = 0;
    std::string campaign;
    std::string state;
    std::string difficulty;
    std::string players_text;
    std::string capacity_text;
    std::optional<std::int64_t> players;
    std::optional<std::int64_t> capacity;
    std::string server_type;
};

class Planner {
public:
    void reset(const SearchOptions& options = {}, const std::vector<std::string>& selected_campaigns = {});
    bool next(Query& query);
    void observe(const Batch& batch);
    std::size_t remaining() const { return pending_.size(); }
    std::size_t saturated() const { return saturated_; }
    bool truncated() const { return truncated_; }
private:
    void add(const Query& query);
    std::deque<Query> pending_;
    std::set<std::string> scheduled_;
    std::set<std::string> campaigns_;
    std::size_t saturated_ = 0;
    bool truncated_ = false;
    SearchOptions options_;
    bool selected_campaigns_ = false;
};

class Catalog {
public:
    void merge(const Batch& batch);
    bool refresh(Lobby lobby, const std::string& timestamp);
    void clear();
    void update_install_states(const std::function<InstallState(const Lobby&)>& determine);
    const std::map<std::uint64_t, LobbyRecord>& records() const { return records_; }
    std::size_t evicted() const { return evicted_; }
    std::uint64_t revision() const { return revision_; }
private:
    std::map<std::uint64_t, LobbyRecord> records_;
    std::size_t evicted_ = 0;
    std::uint64_t revision_ = 0;
    std::uint64_t next_order_ = 0;
};

std::string json_string(const std::string& text);
std::string batch_json(const Batch& batch);
bool append_batch(const std::wstring& path, const Batch& batch, std::string& error, SaveMode mode = SaveMode::Immediate);
bool timed_out(std::uint64_t started_ms, std::uint64_t now_ms, std::uint64_t limit_ms);
std::string ip_text(std::uint32_t address);
bool parse_ipv4_endpoint(const std::string& text, std::uint32_t& address, std::uint16_t& port);
std::wstring lobby_join_url(std::uint64_t id);
bool valid_search_options(const SearchOptions& options, std::string& error);
bool same_search_options(const SearchOptions& first, const SearchOptions& second);
bool matches_display(const Lobby& lobby, const SearchOptions& options, bool hide_invalid_counts, const std::string& text);
std::string campaign_name(const Lobby& lobby);
std::string game_mode_name(const std::string& mode);
std::string game_difficulty_name(const std::string& difficulty);
std::string server_type_name(const std::string& type);
LobbyListRow make_lobby_list_row(const Lobby& lobby);
void sort_lobby_rows(std::vector<LobbyListRow>& rows, LobbySortColumn column, bool descending);
CampaignType campaign_type(const Lobby& lobby);
InstallState install_state_from_evidence(bool local_found, bool scan_complete, bool has_mission, bool ugc_available, std::uint32_t ugc_state);

class HotkeyEdge {
public:
    bool update(bool focused, bool modifiers_match, bool key_down, bool window_message);
private:
    bool held_ = false;
};

}
