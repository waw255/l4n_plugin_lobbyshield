#include "server/server_group.h"
#include "storage/json_config.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <cstdio>
#include <windows.h>

namespace lobbyscreening {
namespace {
std::string lower(std::string text) { for (auto& c : text) if (c >= 'A' && c <= 'Z') c += 'a' - 'A'; return text; }
std::vector<std::string> tokens(std::string text) {
    for (auto& c : text) if (c == ',' || c == ';' || c == '\r' || c == '\n' || c == '\t') c = ' ';
    std::istringstream input(text); std::vector<std::string> result; std::string token;
    while (input >> token) result.push_back(token);
    return result;
}
bool contains(const std::string& text, const std::string& query) { return query.empty() || lower(text).find(lower(query)) != std::string::npos; }
bool ip_matches(const GroupServer& server, const std::string& pattern) {
    std::uint32_t ip = 0; std::uint16_t port = 0;
    if (parse_ipv4_endpoint(pattern, ip, port)) return ip == server.ip && port == server.port;
    const auto slash = pattern.find('/');
    const auto address = pattern.substr(0, slash);
    if (!parse_ipv4_endpoint(address + ":1", ip, port)) return false;
    if (slash == std::string::npos) return ip == server.ip;
    int bits = -1; const auto prefix = pattern.substr(slash + 1);
    const auto parsed = std::from_chars(prefix.data(), prefix.data() + prefix.size(), bits);
    if (parsed.ec != std::errc{} || parsed.ptr != prefix.data() + prefix.size() || bits < 0 || bits > 32) return false;
    const auto mask = bits == 0 ? 0u : 0xffffffffu << (32 - bits);
    return (server.ip & mask) == (ip & mask);
}

}
const char* server_source_name(ServerSource source) {
    static const char* names[]={"Steam 组","互联网","游玩历史","收藏夹"};
    const auto index=static_cast<unsigned>(source); return index<4?names[index]:"服务器";
}
std::string server_display_name(const std::string& bytes) {
    if(bytes.empty()) return "---";
    if(MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),static_cast<int>(bytes.size()),nullptr,0)>0) return bytes;
    // Older Source servers commonly publish GBK/GB18030 names. Decode strictly
    // and require an exact round trip so malformed bytes never become '?' silently.
    for(UINT codepage : {54936u,950u,932u}) {
        const auto size=MultiByteToWideChar(codepage,MB_ERR_INVALID_CHARS,bytes.data(),static_cast<int>(bytes.size()),nullptr,0);
        if(size<=0) continue;
        std::wstring wide(size,L'\0');
        if(!MultiByteToWideChar(codepage,MB_ERR_INVALID_CHARS,bytes.data(),static_cast<int>(bytes.size()),wide.data(),size)) continue;
        if(std::none_of(wide.begin(),wide.end(),[](wchar_t c) { return (c>=0x3040 && c<=0x30ff) || (c>=0x3400 && c<=0x9fff); }) ||
           std::any_of(wide.begin(),wide.end(),[](wchar_t c) { return c==0xfffd || c<0x20 || (c>=0xe000 && c<=0xf8ff); })) continue;
        const auto length=WideCharToMultiByte(codepage,0,wide.data(),size,nullptr,0,nullptr,nullptr);
        std::string roundtrip(length,'\0');
        if(!length || !WideCharToMultiByte(codepage,0,wide.data(),size,roundtrip.data(),length,nullptr,nullptr) || roundtrip!=bytes) continue;
        const auto utf8_length=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide.data(),size,nullptr,0,nullptr,nullptr);
        if(utf8_length<=0) continue;
        std::string utf8(utf8_length,'\0');
        if(WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide.data(),size,utf8.data(),utf8_length,nullptr,nullptr)) return utf8;
    }
    return "[编码错误 - 服务器名未知]";
}
std::string player_duration(double seconds) {
    if(!std::isfinite(seconds) || seconds<0 || seconds>1e12) return "---";
    const auto value=static_cast<unsigned long long>(seconds);
    char text[64]{}; std::snprintf(text,sizeof(text),"%02llu:%02llu:%02llu",value/3600,(value/60)%60,value%60); return text;
}
std::string GroupServer::address() const { return ip_text(ip) + ":" + std::to_string(port); }
std::string server_display_name(const GroupServer& server) { return server.display_name.empty()?server_display_name(server.name):server.display_name; }
void infer_server_gameplay(GroupServer& server) {
    server.mode.clear(); server.difficulty.clear();
    for (auto tag : tokens(lower(server.tags))) {
        const auto colon = tag.find(':'); if (colon != std::string::npos) tag = tag.substr(colon + 1);
        if (tag == "coop" || tag == "realism" || tag == "versus" || tag == "survival" || tag == "scavenge" || tag == "realismversus") server.mode = tag;
        if (tag == "easy" || tag == "normal" || tag == "hard" || tag == "impossible") server.difficulty = tag;
    }
    for (const auto& item : server.rules) {
        const auto key = lower(item.first), value = lower(item.second);
        if (server.mode.empty() && (key == "mp_gamemode" || key == "game:mode" || key == "mode")) server.mode = value;
        if (server.difficulty.empty() && (key == "z_difficulty" || key == "game:difficulty" || key == "difficulty")) server.difficulty = value;
    }
    if (server.difficulty == "expert") server.difficulty = "impossible";
    if (server.difficulty == "advanced") server.difficulty = "hard";
}
void classify_server_map(GroupServer& server, const InstalledMaps& installed) {
    if (!installed.finished()) return;
    const auto matches = [&](const CampaignInfo& info) {
        for (const auto& mode : info.chapters) for (const auto& chapter : mode.second)
            if (_stricmp(chapter.map.c_str(), server.map.c_str()) == 0) return true;
        return false;
    };
    for (const auto& info : installed.official_campaigns()) if (matches(info)) { server.map_type = CampaignType::Official; server.installed = InstallState::Installed; return; }
    server.map_type = server.map.empty() ? CampaignType::Unknown : CampaignType::Addon;
    for (const auto& info : installed.addon_campaigns()) if (matches(info)) { server.installed = InstallState::Installed; return; }
    server.installed = installed.complete() && !server.map.empty() ? InstallState::NotInstalled : InstallState::Unknown;
}
bool matches_server(const GroupServer& server, const GroupFilters& filters, const std::string& extra_search) {
    const bool keywords=filters.use_keywords && !filters.keywords.empty();
    const bool search_text=keywords || !extra_search.empty();
    const auto name=!filters.name.empty() || search_text?server_display_name(server):std::string{};
    if (!contains(name, filters.name) || !contains(server.map, filters.map) ||
        (!filters.mode.empty() && lower(server.mode) != lower(filters.mode)) ||
        (!filters.difficulty.empty() && lower(server.difficulty) != lower(filters.difficulty))) return false;
    if(search_text) {
        const auto all = name + " " + server.address() + " " + server.map + " " + server.description + " " + server.tags;
        if (!contains(all, extra_search)) return false;
        if (keywords) {
            const bool found = std::any_of(filters.keywords.begin(), filters.keywords.end(), [&](const std::string& key) { return contains(all, key); });
            if (filters.keyword_whitelist != found) return false;
        }
    }
    const auto& ips = filters.ip_list;
    if (filters.use_ips && !ips.empty()) {
        const bool found = std::any_of(ips.begin(), ips.end(), [&](const std::string& ip) { return ip_matches(server, ip); });
        if (filters.whitelist != found) return false;
    }
    if (filters.map_filter == CampaignFilter::Official && server.map_type != CampaignType::Official) return false;
    if (filters.map_filter == CampaignFilter::Addon && server.map_type != CampaignType::Addon) return false;
    if (filters.map_filter == CampaignFilter::Installed && server.installed != InstallState::Installed) return false;
    if (filters.map_filter == CampaignFilter::NotInstalled && server.installed != InstallState::NotInstalled) return false;
    return true;
}
void sort_servers(std::vector<const GroupServer*>& servers, ServerSortColumn column, bool descending) {
    const auto text = [](const std::string& a, const std::string& b) {
        return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y) { return x < y; });
    };
    if(column==ServerSortColumn::Name || column==ServerSortColumn::Mode) {
        struct TextServer { const GroupServer* server; std::string value; };
        std::vector<TextServer> ordered; ordered.reserve(servers.size());
        for(const auto* server:servers) ordered.push_back({server,column==ServerSortColumn::Name?server_display_name(*server):server->mode+server->difficulty});
        std::stable_sort(ordered.begin(),ordered.end(),[&](const TextServer& first,const TextServer& second) {
            if(first.value==second.value) return first.server->key()<second.server->key();
            return descending?text(second.value,first.value):text(first.value,second.value);
        });
        for(std::size_t index=0;index<ordered.size();++index) servers[index]=ordered[index].server;
        return;
    }
    if(column==ServerSortColumn::Refreshed || column==ServerSortColumn::Played) {
        struct TimedServer { const GroupServer* server; std::optional<std::int64_t> timestamp; };
        std::vector<TimedServer> ordered; ordered.reserve(servers.size());
        for(const auto* server:servers) {
            auto timestamp=parse_timestamp(column==ServerSortColumn::Refreshed?server->refreshed:server->played_at);
            if(!timestamp && column==ServerSortColumn::Played && server->last_played) timestamp=server->last_played;
            ordered.push_back({server,timestamp});
        }
        std::stable_sort(ordered.begin(),ordered.end(),[&](const TimedServer& first,const TimedServer& second) {
            if(column==ServerSortColumn::Played && first.timestamp.has_value()!=second.timestamp.has_value()) return first.timestamp.has_value();
            int order=0;
            if(first.timestamp && second.timestamp) order=*first.timestamp==*second.timestamp?0:*first.timestamp<*second.timestamp?-1:1;
            else if(column==ServerSortColumn::Refreshed) {
                const auto& first_text=first.server->refreshed; const auto& second_text=second.server->refreshed;
                order=first_text==second_text?0:text(first_text,second_text)?-1:1;
            }
            return order?(descending?order>0:order<0):first.server->key()<second.server->key();
        });
        for(std::size_t index=0;index<ordered.size();++index) servers[index]=ordered[index].server;
        return;
    }
    std::stable_sort(servers.begin(), servers.end(), [&](const GroupServer* a, const GroupServer* b) {
        int order = 0;
        const auto words = [&](const std::string& x, const std::string& y) { return x == y ? 0 : text(x, y) ? -1 : 1; };
        const auto numeric = [](auto x, auto y) { return x == y ? 0 : x < y ? -1 : 1; };
        switch (column) {
        case ServerSortColumn::Favorite: order = numeric(a->favorite,b->favorite); break;
        case ServerSortColumn::Address: order = numeric(a->key(), b->key()); break;
        case ServerSortColumn::Map: order = words(a->map, b->map); break;
        case ServerSortColumn::Players: order = numeric(a->players, b->players); if (!order) order = numeric(a->capacity, b->capacity); break;
        case ServerSortColumn::Ping:
            if ((a->ping < 0) != (b->ping < 0)) return a->ping >= 0;
            order = numeric(a->ping, b->ping); break;
        case ServerSortColumn::Name:case ServerSortColumn::Mode:case ServerSortColumn::Refreshed:case ServerSortColumn::Played:break;
        }
        if (order) return descending ? order > 0 : order < 0;
        return a->key() < b->key();
    });
}
std::vector<std::string> group_query_batches(const std::vector<std::uint32_t>& clan_ids) {
    std::vector<std::string> batches; std::set<std::uint32_t> unique; std::string current;
    for (const auto id : clan_ids) if (id && unique.insert(id).second) {
        const auto token = "grp:" + std::to_string(id) + "i";
        if (!current.empty() && current.size() + 1 + token.size() > 200) { batches.push_back(std::move(current)); current.clear(); }
        if (!current.empty()) current += ','; current += token;
    }
    if (!current.empty()) batches.push_back(std::move(current));
    return batches;
}
bool add_group_rule(std::vector<std::string>& rules, std::string value, bool ip, std::string& error) {
    const auto begin = value.find_first_not_of(" \t\r\n"), end = value.find_last_not_of(" \t\r\n");
    if (begin == std::string::npos) { error = "请先输入内容。"; return false; }
    value = value.substr(begin,end-begin+1);
    if (rules.size() >= 128 || value.size() > 256 || value.find('\0') != std::string::npos || value.find_first_of("\r\n") != std::string::npos) { error = "名单最多 128 条，每条最多 256 字节。"; return false; }
    if (ip) {
        GroupServer dummy; std::uint32_t address = 0; std::uint16_t port = 0;
        const auto slash = value.find('/');
        const auto prefix = slash == std::string::npos ? value : value.substr(0,slash);
        if (!parse_ipv4_endpoint(prefix + ":1",address,port) && (slash != std::string::npos || !parse_ipv4_endpoint(value,address,port))) { error = "请输入 IP、IP:端口或 CIDR。"; return false; }
        dummy.ip = address; dummy.port = port;
        if (!ip_matches(dummy,value)) { error = "IP 或 CIDR 格式无效。"; return false; }
    }
    if (std::any_of(rules.begin(),rules.end(),[&](const std::string& rule) { return lower(rule) == lower(value); })) { error = "这条内容已存在。"; return false; }
    rules.push_back(std::move(value)); error.clear(); return true;
}
bool save_group_filters(const std::filesystem::path& path, const GroupFilters& f, std::string& error, SaveMode mode) {
    return write_config_json(path,f,error,mode);
}
bool load_group_filters(const std::filesystem::path& path, GroupFilters& filters, std::string& error) {
    std::string content; if(!read_storage_file(path,content,128*1024,error)) return false;
    return parse_config_json(content,filters,error);
}
std::string serialize_group_servers(const std::map<std::uint64_t, GroupServer>& servers) {
    std::ostringstream out; out << std::setprecision(9) << "version 2\n";
    for (const auto& entry : servers) {
        const auto& s = entry.second;
        out << "server " << s.ip << ' ' << s.port << ' ' << s.query_port << ' ' << s.steam_id << ' ' << s.ping << ' ' << s.players << ' ' << s.capacity << ' ' << s.bots << ' ' << s.version
            << ' ' << s.app_id << ' ' << s.last_played << ' ' << s.no_refresh << ' ' << std::quoted(s.directory)
            << ' ' << s.password << ' ' << s.secure << ' ' << s.responded << ' ' << s.rules_known << ' ' << s.players_known << ' ' << std::quoted(s.name) << ' ' << std::quoted(s.map)
            << ' ' << std::quoted(s.description) << ' ' << std::quoted(s.tags) << ' ' << std::quoted(s.mode) << ' ' << std::quoted(s.difficulty) << ' ' << std::quoted(s.refreshed) << '\n';
        out << "source " << s.key() << ' ' << s.sources << ' ' << s.favorite << ' ' << std::quoted(s.played_at) << '\n';
        for (const auto& rule : s.rules) out << "rule " << s.key() << ' ' << std::quoted(rule.first) << ' ' << std::quoted(rule.second) << '\n';
        for (const auto& player : s.player_list) out << "player " << s.key() << ' ' << std::quoted(player.name) << ' ' << player.score << ' ' << player.seconds << '\n';
        if (!s.rules_refreshed.empty()) out << "rules_time " << s.key() << ' ' << std::quoted(s.rules_refreshed) << '\n';
        if (!s.players_refreshed.empty()) out << "players_time " << s.key() << ' ' << std::quoted(s.players_refreshed) << '\n';
    }
    return out.str();
}
bool save_group_servers(const std::filesystem::path& path, const std::map<std::uint64_t, GroupServer>& servers, std::string& error, SaveMode mode) {
    return write_storage_file(path,serialize_group_servers(servers),error,mode,cache_write_policy);
}
bool load_group_servers(const std::filesystem::path& path, std::map<std::uint64_t, GroupServer>& servers, std::string& error) {
    std::string content; if(!read_storage_file(path,content,32*1024*1024,error)) return false;
    return parse_group_servers(content,servers,error);
}
bool parse_group_servers(const std::string& content, std::map<std::uint64_t, GroupServer>& servers, std::string& error) {
    std::istringstream in(content); std::map<std::uint64_t, GroupServer> loaded; std::string key; int version = 0;
    while (in >> key) {
        if (key == "version") in >> version;
        else if (key == "server") {
            GroupServer s; unsigned port = 0, query = 0;
            in >> s.ip >> port >> query >> s.steam_id >> s.ping >> s.players >> s.capacity >> s.bots >> s.version
                >> s.app_id >> s.last_played >> s.no_refresh >> std::quoted(s.directory)
                >> s.password >> s.secure >> s.responded >> s.rules_known >> s.players_known >> std::quoted(s.name) >> std::quoted(s.map)
                >> std::quoted(s.description) >> std::quoted(s.tags) >> std::quoted(s.mode) >> std::quoted(s.difficulty) >> std::quoted(s.refreshed);
            if (!s.ip || port < 1 || port > 65535 || query > 65535 || s.name.size() > 8192 || s.tags.size() > 8192 || loaded.size() >= 5000) return false;
            s.port = static_cast<std::uint16_t>(port); s.query_port = static_cast<std::uint16_t>(query);
            s.display_name=server_display_name(s.name);
            loaded[s.key()] = std::move(s);
        } else if (key == "source") {
            std::uint64_t id=0; unsigned mask=0; bool favorite=false; std::string played;
            in >> id >> mask >> favorite >> std::quoted(played);
            const auto found=loaded.find(id);
            if(found==loaded.end() || mask>15 || played.size()>64) return false;
            found->second.sources=mask; found->second.favorite=favorite; found->second.played_at=std::move(played);
        } else if (key == "rule") {
            std::uint64_t id = 0; std::string name, value; in >> id >> std::quoted(name) >> std::quoted(value);
            const auto found = loaded.find(id);
            if (found == loaded.end() || name.size() > 255 || value.size() > 8192 || found->second.rules.size() >= 1024) return false;
            found->second.rules[name] = value;
        } else if (key == "player") {
            std::uint64_t id = 0; ServerPlayer player; in >> id >> std::quoted(player.name) >> player.score >> player.seconds;
            const auto found = loaded.find(id);
            if (found == loaded.end() || player.name.size() > 8192 || !std::isfinite(player.seconds) || player.seconds < 0 || found->second.player_list.size() >= 256) return false;
            found->second.player_list.push_back(std::move(player));
        } else if (key == "rules_time" || key == "players_time") {
            std::uint64_t id = 0; std::string time; in >> id >> std::quoted(time);
            const auto found = loaded.find(id);
            if (found == loaded.end() || time.size() > 64) return false;
            (key == "rules_time" ? found->second.rules_refreshed : found->second.players_refreshed) = std::move(time);
        } else return false;
        if (!in) { error = "Steam 组服务器记录格式无效。"; return false; }
    }
    if (!in.eof() || (version != 1 && version != 2)) return false;
    servers = std::move(loaded); error.clear(); return true;
}

HostStartPlan plan_host_start(const HostProfile& profile, const std::vector<const GroupServer*>& rows, std::uint64_t preferred) {
    HostStartPlan plan; plan.profile = profile;
    if (profile.server_source < 0 || profile.server_source > 3) return plan;
    const auto& selected = profile.server_source == 0 ? profile.group_servers : profile.other_servers[profile.server_source - 1];
    // Best available without a selection always delegates to the game, on any tab.
    plan.native_start = !preferred && (profile.server_type == "official" || profile.server_type == "local" ||
        (profile.server_type == "dedicated" && selected.empty()));
    if (plan.native_start) return plan;
    // An explicit list action follows the existing tab/type link. Merely loading
    // or starting a profile must preserve the selected server type.
    if (preferred) plan.profile.server_type = profile.server_source == 0 ? "group" : "dedicated";
    std::set<std::uint64_t> seen;
    for (const auto* server : rows) if (server && (preferred || selected.empty() ||
        std::find(selected.begin(), selected.end(), server->address()) != selected.end()) && seen.insert(server->key()).second)
        plan.servers.push_back(server->key());
    if (preferred) {
        const auto first = std::find(plan.servers.begin(), plan.servers.end(), preferred);
        if (first == plan.servers.end()) plan.servers.clear();
        else std::rotate(plan.servers.begin(), first, plan.servers.end());
    }
    return plan;
}

}
