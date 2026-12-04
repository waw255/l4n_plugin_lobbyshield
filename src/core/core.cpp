#include "core/core.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <charconv>
#include <sstream>
#include <windows.h>

namespace lobbyscreening {
namespace {
constexpr std::size_t max_queries = 2000;
constexpr std::size_t max_campaigns = 256;
constexpr std::size_t max_lobbies = 20000;

std::string bytes_hex(const std::string& value) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(value.size() * 2);
    for (unsigned char byte : value) {
        out.push_back(digits[byte >> 4]);
        out.push_back(digits[byte & 15]);
    }
    return out;
}

bool valid_utf8(const std::string& value) {
    if (value.empty()) return true;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                               static_cast<int>(value.size()), nullptr, 0) > 0;
}

void add_json_text(std::ostringstream& out, const char* name, const std::string& value) {
    out << json_string(name) << ':' << json_string(value);
    if (!valid_utf8(value)) out << ',' << json_string(std::string(name) + "_bytes_hex") << ':' << json_string(bytes_hex(value));
}
}

std::string Query::key() const {
    return std::to_string(mode.size()) + ':' + mode + std::to_string(state.size()) + ':' + state +
           std::to_string(difficulty.size()) + ':' + difficulty + std::to_string(campaign.size()) + ':' + campaign + ':' + campaign_key;
}

std::string Query::label() const {
    std::string result;
    for (const auto& item : {std::make_pair("mode", mode), std::make_pair("state", state),
                             std::make_pair("difficulty", difficulty), std::make_pair("campaign", campaign)}) {
        if (!item.second.empty()) {
            if (!result.empty()) result += ", ";
            result += item.first;
            result += '=';
            result += item.second;
        }
    }
    if (!campaign.empty() && campaign_key != "Game:campaign") result += ", field=" + campaign_key;
    return result.empty() ? "all" : result;
}

std::string Lobby::value(const std::string& name) const {
    for (const auto& item : metadata) {
        if (_stricmp(item.first.c_str(), name.c_str()) == 0) return item.second;
    }
    return {};
}

void Planner::add(const Query& query) {
    if (scheduled_.count(query.key())) return;
    if (scheduled_.size() >= max_queries) { truncated_ = true; return; }
    scheduled_.insert(query.key());
    pending_.push_back(query);
}

void Planner::reset(const SearchOptions& options, const std::vector<std::string>& selected_campaigns) {
    pending_.clear();
    scheduled_.clear();
    campaigns_.clear();
    saturated_ = 0;
    truncated_ = false;
    options_ = options;
    selected_campaigns_ = !selected_campaigns.empty();
    Query initial;
    initial.options = options_;
    initial.mode = options_.mode;
    initial.difficulty = options_.difficulty;
    std::vector<std::string> states = options_.state == "playing" ? std::vector<std::string>{"game", "finale"} : std::vector<std::string>{options_.state};
    const auto campaigns = selected_campaigns.empty() ? std::vector<std::string>{""} : selected_campaigns;
    for (const auto& campaign : campaigns) {
        initial.campaign = campaign;
        initial.campaign_key = campaign.rfind("missions/", 0) == 0 ? "Game:MissionInfo:MissionFile" : "Game:campaign";
        for (const auto& state : states) {
            initial.state = state;
            add(initial);
            if (state.empty()) for (const char* value : {"lobby", "game", "finale"}) { Query query = initial; query.state = value; add(query); }
            if (initial.mode.empty()) for (const char* value : {"coop", "realism", "versus", "survival", "scavenge"}) { Query query = initial; query.mode = value; add(query); }
            if (initial.difficulty.empty()) for (const char* value : {"easy", "normal", "hard", "impossible"}) { Query query = initial; query.difficulty = value; add(query); }
        }
    }
}

bool Planner::next(Query& query) {
    if (pending_.empty()) return false;
    query = std::move(pending_.front());
    pending_.pop_front();
    return true;
}

void Planner::observe(const Batch& batch) {
    if (batch.status != "success") return;
    for (const Lobby& lobby : batch.lobbies) {
        const std::string campaign = lobby.value("Game:campaign");
        if (!selected_campaigns_ && !campaign.empty() && campaigns_.size() < max_campaigns && campaigns_.insert(campaign).second) {
            Query query;
            query.campaign = campaign;
            query.options = options_;
            query.mode = options_.mode;
            query.difficulty = options_.difficulty;
            if (options_.state == "playing") {
                query.state = "game"; add(query);
                query.state = "finale"; add(query);
            } else { query.state = options_.state; add(query); }
        }
    }
    if (batch.returned < static_cast<unsigned int>(batch.query.options.result_limit)) return;
    ++saturated_;
    if (batch.query.state.empty()) {
        for (const char* state : {"lobby", "game", "finale"}) { Query query = batch.query; query.state = state; add(query); }
    } else if (batch.query.mode.empty()) {
        for (const char* mode : {"coop", "realism", "versus", "survival", "scavenge"}) { Query query = batch.query; query.mode = mode; add(query); }
    } else if (batch.query.difficulty.empty()) {
        for (const char* difficulty : {"easy", "normal", "hard", "impossible"}) { Query query = batch.query; query.difficulty = difficulty; add(query); }
    } else if (batch.query.campaign.empty()) {
        for (const auto& campaign : campaigns_) { Query query = batch.query; query.campaign = campaign; add(query); }
    }
}

bool Catalog::refresh(Lobby lobby,const std::string& timestamp) {
    const auto found=records_.find(lobby.id);
    if(found==records_.end())return false;
    found->second.lobby=std::move(lobby);
    found->second.last_seen=timestamp;
    ++revision_;
    return true;
}
void Catalog::clear() { records_.clear(); evicted_ = 0; next_order_=0; ++revision_; }

void Catalog::update_install_states(const std::function<InstallState(const Lobby&)>& determine) {
    for (auto& entry : records_) {
        const auto state = determine(entry.second.lobby);
        if (entry.second.lobby.install_state != state) {
            entry.second.lobby.install_state = state;
            ++revision_;
        }
    }
}

void Catalog::merge(const Batch& batch) {
    if (!batch.lobbies.empty()) ++revision_;
    for (const auto& lobby : batch.lobbies) {
        if (!lobby.id) continue;
        auto found = records_.find(lobby.id);
        if (found == records_.end()) {
            if (records_.size() >= max_lobbies) { records_.erase(records_.begin()); ++evicted_; }
            LobbyRecord record;
            record.search_order=++next_order_;
            record.first_seen = batch.timestamp;
            found = records_.emplace(lobby.id, std::move(record)).first;
        }
        found->second.lobby = lobby;
        found->second.last_seen = batch.timestamp;
        ++found->second.observations;
    }
}

std::string json_string(const std::string& text) {
    const bool utf8 = valid_utf8(text);
    std::string out = "\"";
    char escape[7];
    for (unsigned char character : text) {
        if (character == '"' || character == '\\') { out.push_back('\\'); out.push_back(static_cast<char>(character)); }
        else if (character < 0x20 || (!utf8 && character >= 0x80)) {
            std::snprintf(escape, sizeof(escape), "\\u%04x", character);
            out += escape;
        } else out.push_back(static_cast<char>(character));
    }
    return out + '"';
}

std::string batch_json(const Batch& batch) {
    std::ostringstream out;
    out << "{\"timestamp_utc\":" << json_string(batch.timestamp) << ",\"status\":" << json_string(batch.status)
        << ",\"error\":" << json_string(batch.error) << ",\"query\":{";
    add_json_text(out, "mode", batch.query.mode); out << ',';
    add_json_text(out, "state", batch.query.state); out << ',';
    add_json_text(out, "difficulty", batch.query.difficulty); out << ',';
    add_json_text(out, "campaign", batch.query.campaign);
    out << ',';
    add_json_text(out, "campaign_key", batch.query.campaign_key);
    const auto& options = batch.query.options;
    out << ",\"distance\":" << options.distance << ",\"result_limit\":" << options.result_limit
        << ",\"available_slots\":" << options.available_slots << ",\"string_filters\":[";
    bool first_filter = true;
    for (const auto& filter : options.string_filters) {
        if (!filter.enabled) continue;
        if (!first_filter) out << ',';
        first_filter = false;
        out << '{'; add_json_text(out, "key", filter.key); out << ','; add_json_text(out, "value", filter.value);
        out << ",\"comparison\":" << filter.comparison << '}';
    }
    out << "],\"numerical_filters\":[";
    first_filter = true;
    for (const auto& filter : options.numerical_filters) {
        if (!filter.enabled) continue;
        if (!first_filter) out << ',';
        first_filter = false;
        out << '{'; add_json_text(out, "key", filter.key);
        out << ",\"value\":" << filter.value << ",\"comparison\":" << filter.comparison << '}';
    }
    out << ']';
    out << ",\"near_filter\":";
    if (options.use_near) {
        out << '{'; add_json_text(out, "key", options.near_key); out << ",\"value\":" << options.near_value << '}';
    } else out << "null";
    out << "},\"returned\":" << batch.returned << ",\"possibly_truncated\":" << (batch.status == "success" && batch.returned >= static_cast<unsigned int>(options.result_limit) ? "true" : "false");
    if (batch.has_display_filter) {
        out << ",\"display_filter\":{\"campaign\":" << static_cast<int>(batch.display_options.campaign_filter) << ",\"state\":" << json_string(batch.display_options.state)
            << ",\"difficulty\":" << json_string(batch.display_options.difficulty) << ",\"hide_invalid_counts\":" << (batch.hide_invalid_counts ? "true" : "false")
            << ",\"text\":" << json_string(batch.display_text) << '}';
    }
    out << ",\"lobbies\":[";
    bool first_lobby = true;
    for (const auto& lobby : batch.lobbies) {
        if (!first_lobby) out << ',';
        first_lobby = false;
        out << "{\"id\":" << json_string(std::to_string(lobby.id))
            << ",\"steam_member_count\":" << (lobby.members > 0 ? std::to_string(lobby.members) : "null")
            << ",\"steam_member_limit\":" << (lobby.limit > 0 ? std::to_string(lobby.limit) : "null")
            << ",\"install_state\":" << json_string(lobby.install_state == InstallState::Installed ? "installed" : lobby.install_state == InstallState::NotInstalled ? "not_installed" : "unknown")
            << ",\"server\":";
        if (lobby.server_available) out << "{\"ip\":" << json_string(lobby.server_ip ? ip_text(lobby.server_ip) : "") << ",\"port\":" << lobby.server_port << ",\"steam_id\":" << json_string(std::to_string(lobby.server_id))
            << ",\"address_source\":" << (lobby.server_address_source == ServerAddressSource::Steam ? "\"steam\"" : lobby.server_address_source == ServerAddressSource::LobbyMetadata ? "\"lobby_metadata\"" : "null") << '}';
        else out << "null";
        out << ",\"metadata_errors\":" << lobby.metadata_errors << ",\"metadata\":[";
        bool first_item = true;
        for (const auto& item : lobby.metadata) {
            if (!first_item) out << ',';
            first_item = false;
            out << '{'; add_json_text(out, "key", item.first); out << ','; add_json_text(out, "value", item.second); out << '}';
        }
        out << "]}";
    }
    return out.str() + "]}";
}

bool append_batch(const std::wstring& path,const Batch& batch,std::string& error,SaveMode mode) {
    return write_storage_file(path,batch_json(batch)+'\n',error,mode,log_write_policy,true);
}

bool timed_out(std::uint64_t started_ms, std::uint64_t now_ms, std::uint64_t limit_ms) {
    return now_ms >= started_ms && now_ms - started_ms >= limit_ms;
}

bool HotkeyEdge::update(bool focused, bool modifiers_match, bool key_down, bool window_message) {
    const bool active = (focused && modifiers_match && key_down) || window_message;
    const bool pressed = active && !held_;
    held_ = active;
    return pressed;
}

std::string ip_text(std::uint32_t address) {
    return std::to_string((address >> 24) & 255) + '.' + std::to_string((address >> 16) & 255) + '.' +
           std::to_string((address >> 8) & 255) + '.' + std::to_string(address & 255);
}

bool parse_ipv4_endpoint(const std::string& text, std::uint32_t& address, std::uint16_t& port) {
    std::uint32_t result = 0;
    std::size_t start = 0;
    for (int index = 0; index < 4; ++index) {
        const auto separator = text.find(index == 3 ? ':' : '.', start);
        if (separator == std::string::npos || separator == start) return false;
        unsigned int octet = 0;
        const auto parsed = std::from_chars(text.data() + start, text.data() + separator, octet);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + separator || octet > 255) return false;
        result = (result << 8) | octet;
        start = separator + 1;
    }
    unsigned int parsed_port = 0;
    const auto parsed = std::from_chars(text.data() + start, text.data() + text.size(), parsed_port);
    if (!result || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || !parsed_port || parsed_port > 65535) return false;
    address = result;
    port = static_cast<std::uint16_t>(parsed_port);
    return true;
}

std::wstring lobby_join_url(std::uint64_t id) {
    return id ? L"steam://joinlobby/550/" + std::to_wstring(id) : std::wstring{};
}

bool valid_search_options(const SearchOptions& options, std::string& error) {
    if (options.mode != "" && options.mode != "coop" && options.mode != "realism" && options.mode != "versus" && options.mode != "survival" && options.mode != "scavenge") { error = "搜索模式无效。"; return false; }
    if (options.state != "" && options.state != "lobby" && options.state != "playing") { error = "搜索状态无效。"; return false; }
    if (options.difficulty != "" && options.difficulty != "easy" && options.difficulty != "normal" && options.difficulty != "hard" && options.difficulty != "impossible") { error = "搜索难度无效。"; return false; }
    if (options.distance < 0 || options.distance > 3) { error = "距离必须为 0 至 3。"; return false; }
    if (options.result_limit < 1 || options.result_limit > 50) { error = "每批结果上限必须为 1 至 50。"; return false; }
    if (options.available_slots < 0 || options.available_slots > 250) { error = "空位数量必须为 0 至 250。"; return false; }
    const auto valid_key = [](const std::string& value) { return !value.empty() && value.size() < 256 && value.find('\0') == std::string::npos; };
    const auto valid_comparison = [](int value) { return value >= -2 && value <= 3; };
    if (options.string_filters.size() > 32 || options.numerical_filters.size() > 32) { error = "每类比较条件最多 32 条。"; return false; }
    for (const auto& filter : options.string_filters) if ((filter.enabled && !valid_key(filter.key)) || filter.key.size() >= 256 || !valid_comparison(filter.comparison) || filter.value.size() >= 8192 || filter.value.find('\0') != std::string::npos) { error = "字符串条件的字段、值或比较方式无效。"; return false; }
    for (const auto& filter : options.numerical_filters) if ((filter.enabled && !valid_key(filter.key)) || filter.key.size() >= 256 || !valid_comparison(filter.comparison)) { error = "数字条件的字段或比较方式无效。"; return false; }
    if (options.use_near && !valid_key(options.near_key)) { error = "接近值排序的字段无效。"; return false; }
    error.clear();
    return true;
}

bool same_search_options(const SearchOptions& first, const SearchOptions& second) {
    return first.mode == second.mode && first.state == second.state && first.difficulty == second.difficulty &&
           first.campaign_filter == second.campaign_filter && first.distance == second.distance &&
           first.result_limit == second.result_limit && first.available_slots == second.available_slots &&
           first.string_filters == second.string_filters && first.numerical_filters == second.numerical_filters &&
           first.use_near == second.use_near && first.near_key == second.near_key && first.near_value == second.near_value;
}

std::string campaign_name(const Lobby& lobby) {
    static const char* names[] = {"", "死亡中心", "黑色狂欢节", "沼泽激战", "暴风骤雨", "教区", "短暂时刻", "牺牲", "毫不留情", "坠机险途", "死亡丧钟", "寂静时分", "血腥收获", "刺骨寒溪", "最后一搏"};
    const auto campaign = lobby.value("Game:campaign");
    if (campaign.size() >= 6 && _strnicmp(campaign.c_str(), "L4D2C", 5) == 0) {
        int number = 0;
        const auto parsed = std::from_chars(campaign.data() + 5, campaign.data() + campaign.size(), number);
        if (parsed.ec == std::errc{} && parsed.ptr == campaign.data() + campaign.size() && number >= 1 && number <= 14) return names[number];
    }
    const auto title = lobby.value("Game:MissionInfo:DisplayTitle");
    return title.empty() ? campaign : title;
}

std::string game_mode_name(const std::string& value) {
    for (const auto& item : {std::make_pair("coop", "战役"), {"realism", "写实"}, {"versus", "对抗"}, {"survival", "生存"}, {"scavenge", "清道夫"}})
        if (_stricmp(value.c_str(), item.first) == 0) return item.second;
    return value.empty() ? "---" : value;
}
std::string game_difficulty_name(const std::string& value) {
    for (const auto& item : {std::make_pair("easy", "简单"), {"normal", "中等"}, {"hard", "困难"}, {"impossible", "专家"}})
        if (_stricmp(value.c_str(), item.first) == 0) return item.second;
    return value.empty() ? "---" : value;
}
std::string server_type_name(const std::string& value) {
    for (const auto& item : {std::make_pair("official", "Steam 官方"), {"listen", "个人本地"}, {"local", "个人本地"}, {"dedicated", "云服务器"}, {"group", "Steam 组"}})
        if (_stricmp(value.c_str(), item.first) == 0) return item.second;
    return value.empty() ? "---" : value;
}

LobbyListRow make_lobby_list_row(const Lobby& lobby) {
    const auto display = [](const std::string& value) {
        if (value.empty()) return std::string("---");
        return valid_utf8(value) ? value : std::string("[非 UTF-8 数据，原始字节已保存在记录中]");
    };
    const auto number = [](const std::string& value) -> std::optional<std::int64_t> {
        std::int64_t result = 0;
        const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
        if (value.empty() || parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) return std::nullopt;
        return result;
    };
    LobbyListRow row;
    row.id = lobby.id;
    row.campaign = display(campaign_name(lobby));
    const auto state = lobby.value("Game:state");
    row.state = _stricmp(state.c_str(), "lobby") == 0 ? "大厅等待中" : display(state);
    if (_stricmp(state.c_str(), "game") == 0 || _stricmp(state.c_str(), "finale") == 0 || _stricmp(state.c_str(), "playing") == 0) {
        const auto chapter = number(lobby.value("Game:chapter"));
        row.state = chapter && *chapter > 0 && *chapter <= 250 ? "游戏中 - 第 " + std::to_string(*chapter) + " 章" : "游戏中 - 第---章";
    }
    const auto difficulty = lobby.value("Game:difficulty");
    row.difficulty = game_mode_name(lobby.value("Game:mode")) + "/" + game_difficulty_name(difficulty);
    row.server_type = server_type_name(lobby.value("Options:server"));
    const auto players = lobby.value("Members:numPlayers");
    const auto capacity = lobby.value("Members:numSlots");
    row.players_text = display(players);
    row.capacity_text = display(capacity);
    row.players = number(players);
    row.capacity = number(capacity);
    return row;
}

void sort_lobby_rows(std::vector<LobbyListRow>& rows, LobbySortColumn column, bool descending) {
    const auto compare_text = [](const std::string& first, const std::string& second) {
        const auto mismatch = std::mismatch(first.begin(), first.end(), second.begin(), second.end());
        if (mismatch.first == first.end() || mismatch.second == second.end())
            return first.size() < second.size() ? -1 : first.size() > second.size() ? 1 : 0;
        return static_cast<unsigned char>(*mismatch.first) < static_cast<unsigned char>(*mismatch.second) ? -1 : 1;
    };
    const auto compare_optional = [descending](const std::optional<std::int64_t>& first, const std::optional<std::int64_t>& second) {
        if (first.has_value() != second.has_value()) return first ? -1 : 1;
        if (!first || *first == *second) return 0;
        const int order = *first < *second ? -1 : 1;
        return descending ? -order : order;
    };
    std::sort(rows.begin(), rows.end(), [&](const LobbyListRow& first, const LobbyListRow& second) {
        int order = 0;
        switch (column) {
        case LobbySortColumn::Id: order = first.id < second.id ? -1 : first.id > second.id ? 1 : 0; break;
        case LobbySortColumn::Campaign: order = compare_text(first.campaign, second.campaign); break;
        case LobbySortColumn::State: order = compare_text(first.state, second.state); break;
        case LobbySortColumn::Difficulty: order = compare_text(first.difficulty, second.difficulty); break;
        case LobbySortColumn::Server: order = compare_text(first.server_type, second.server_type); break;
        case LobbySortColumn::Players:
            order = compare_optional(first.players, second.players);
            if (!order) order = compare_optional(first.capacity, second.capacity);
            break;
        }
        if (order && column != LobbySortColumn::Players && descending) order = -order;
        return order ? order < 0 : first.id < second.id;
    });
}

CampaignType campaign_type(const Lobby& lobby) {
    const auto builtin = lobby.value("Game:MissionInfo:BuiltIn");
    const auto addon = lobby.value("Game:MissionInfo:addon");
    if (builtin == "1") return CampaignType::Official;
    if (builtin == "0" || addon == "1") return CampaignType::Addon;
    const auto campaign = lobby.value("Game:campaign");
    if (campaign.size() >= 6 && _strnicmp(campaign.c_str(), "L4D2C", 5) == 0) {
        int number = 0;
        const auto parsed = std::from_chars(campaign.data() + 5, campaign.data() + campaign.size(), number);
        if (parsed.ec == std::errc{} && parsed.ptr == campaign.data() + campaign.size() && number >= 1 && number <= 14) return CampaignType::Official;
    }
    return CampaignType::Unknown;
}

InstallState install_state_from_evidence(bool local_found, bool scan_complete, bool has_mission, bool ugc_available, std::uint32_t ugc_state) {
    if (local_found || (ugc_available && (ugc_state & 4u))) return InstallState::Installed;
    if (scan_complete && has_mission && ugc_available && !(ugc_state & (4u | 8u | 16u | 32u))) return InstallState::NotInstalled;
    return InstallState::Unknown;
}

bool matches_display(const Lobby& lobby, const SearchOptions& options, bool hide_invalid_counts, const std::string& text) {
    if (hide_invalid_counts) {
        const auto players = lobby.value("Members:numPlayers");
        const auto slots = lobby.value("Members:numSlots");
        int player_count = 0, slot_count = 0;
        const auto parsed_players = std::from_chars(players.data(), players.data() + players.size(), player_count);
        const auto parsed_slots = std::from_chars(slots.data(), slots.data() + slots.size(), slot_count);
        if (!players.empty() && !slots.empty() && parsed_players.ec == std::errc{} && parsed_players.ptr == players.data() + players.size() &&
            parsed_slots.ec == std::errc{} && parsed_slots.ptr == slots.data() + slots.size() && player_count >= 0 && slot_count >= 0 && player_count > slot_count) return false;
    }
    auto contains = [&](const std::string& key, const std::string& wanted) {
        if (wanted.empty()) return true;
        const auto value = lobby.value(key);
        return _stricmp(value.c_str(), wanted.c_str()) == 0;
    };
    if (!contains("Game:mode", options.mode) || !contains("Game:difficulty", options.difficulty)) return false;
    if (options.state == "playing") {
        if (!contains("Game:state", "game") && !contains("Game:state", "finale")) return false;
    } else if (!contains("Game:state", options.state)) return false;
    if (!text.empty()) {
        std::string haystack = std::to_string(lobby.id) + " " + campaign_name(lobby) + " " + lobby.value("Game:MissionInfo:Author");
        if (haystack.find(text) == std::string::npos) return false;
    }
    const auto type = campaign_type(lobby);
    if (options.campaign_filter == CampaignFilter::Official && type != CampaignType::Official) return false;
    if (options.campaign_filter == CampaignFilter::Addon && type != CampaignType::Addon) return false;
    if (options.campaign_filter == CampaignFilter::Installed && (type != CampaignType::Addon || lobby.install_state != InstallState::Installed)) return false;
    if (options.campaign_filter == CampaignFilter::NotInstalled && (type != CampaignType::Addon || lobby.install_state != InstallState::NotInstalled)) return false;
    return true;
}

}
