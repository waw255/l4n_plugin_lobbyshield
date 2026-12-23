#include "storage/config.h"
#include "storage/json_config.h"
#include <algorithm>
#include <cmath>
#include <windows.h>

namespace lobbyscreening {
namespace {

bool valid_config(const FilterConfig& config, std::string& error, bool allow_draft) {
    if(config.type_filters.size()>128 || std::any_of(config.type_filters.begin(),config.type_filters.end(),[](const auto& r){
        return static_cast<int>(r.type)<0 || static_cast<int>(r.type)>2 || r.text.size()>8192 || r.text.find('\0')!=std::string::npos;
    })){error="类型筛选规则数量、类型或长度无效。";return false;}
    auto search = config.search;
    if (allow_draft) {
        search.result_limit = (std::clamp)(search.result_limit, 1, 50);
        search.available_slots = (std::clamp)(search.available_slots, 0, 250);
        if (search.near_key.empty()) search.use_near = false;
        for (auto& filter : search.string_filters) if (filter.key.empty()) filter.enabled = false;
        for (auto& filter : search.numerical_filters) if (filter.key.empty()) filter.enabled = false;
    }
    if (!valid_search_options(search, error)) return false;
    const auto& display = config.display;
    if (static_cast<int>(display.campaign_filter) < 0 || static_cast<int>(display.campaign_filter) > 4 ||
        (display.state != "" && display.state != "lobby" && display.state != "playing") ||
        (display.difficulty != "" && display.difficulty != "easy" && display.difficulty != "normal" && display.difficulty != "hard" && display.difficulty != "impossible") ||
        config.keyword.size() > (allow_draft ? 8191u : 255u) || config.keyword.find('\0') != std::string::npos) {
        error = "显示筛选配置无效。"; return false;
    }
    return true;
}

}

bool ensure_default_config(const std::filesystem::path& directory, std::string& error) {
    if (directory.empty()) { error = "无法找到配置目录。"; return false; }
    std::error_code filesystem_error;
    std::filesystem::create_directories(directory, filesystem_error);
    if (filesystem_error) { error = "无法创建配置目录。"; return false; }
    const auto path = directory / L"default.json";
    const bool exists = std::filesystem::exists(path, filesystem_error);
    if (filesystem_error) { error = "无法检查默认配置文件。"; return false; }
    if (exists) { error.clear(); return true; }
    return save_filter_config(path, FilterConfig{}, error);
}

bool same_filter_config(const FilterConfig& first, const FilterConfig& second) {
    return same_search_options(first.search, second.search) && same_search_options(first.display, second.display) &&
           first.hide_invalid_counts == second.hide_invalid_counts && first.verify_entry == second.verify_entry && first.keyword == second.keyword &&
           first.fetch_server_data==second.fetch_server_data && first.hide_without_server_data==second.hide_without_server_data &&
           first.type_filters_enabled==second.type_filters_enabled && first.type_filters==second.type_filters;
}

bool save_filter_config(const std::filesystem::path& path, const FilterConfig& config, std::string& error, const std::string& source, bool allow_draft, SaveMode mode) {
    if (!valid_config(config,error,allow_draft)) return false;
    if (source.size()>255 || source.find('\0')!=std::string::npos) { error="配置来源无效。"; return false; }
    try { return write_storage_file(path,config_json(config,source),error,mode); }
    catch(const std::exception&) { error="配置含无效的 UTF-8 文字。"; return false; }
}

bool load_filter_config(const std::filesystem::path& path, FilterConfig& config, std::string& error, std::string* source, bool allow_draft) {
    std::string content;
    if(!read_storage_file(path,content,2*1024*1024,error)) return false;
    FilterConfig loaded; std::string origin;
    if(!parse_config_json(content,loaded,error,&origin) || origin.size()>255 || origin.find('\0')!=std::string::npos || !valid_config(loaded,error,allow_draft)) return false;
    // This channel option was removed; keep the loaded profile's visible state accurate.
    if (loaded.display.campaign_filter == CampaignFilter::NotInstalled) loaded.display.campaign_filter = CampaignFilter::Any;
    config=std::move(loaded); if(source) *source=std::move(origin); return true;
}

bool config_filename(const std::string& name, std::filesystem::path& filename) {
    if (name.empty() || name.size() > 120 || name.back() == '.' || name.back() == ' ') return false;
    if (name.find_first_of("\\/:*?\"<>|\r\n") != std::string::npos || _stricmp(name.c_str(), "default") == 0 || _stricmp(name.c_str(), "last") == 0) return false;
    for (unsigned char character : name) if (character < 32) return false;
    const auto dot = name.find('.');
    auto stem = name.substr(0, dot);
    if (_stricmp(stem.c_str(), "CON") == 0 || _stricmp(stem.c_str(), "PRN") == 0 || _stricmp(stem.c_str(), "AUX") == 0 || _stricmp(stem.c_str(), "NUL") == 0) return false;
    for (int number = 1; number <= 9; ++number) if (_stricmp(stem.c_str(), ("COM" + std::to_string(number)).c_str()) == 0 || _stricmp(stem.c_str(), ("LPT" + std::to_string(number)).c_str()) == 0) return false;
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(), static_cast<int>(name.size()), nullptr, 0);
    if (!size) return false;
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(), static_cast<int>(name.size()), wide.data(), size)) return false;
    filename = wide + L".json";
    return true;
}

bool save_window_geometry(const std::filesystem::path& path, const WindowGeometry& geometry, SaveMode mode) {
    std::string error;
    return write_config_json(path,geometry,error,mode);
}

bool load_window_geometry(const std::filesystem::path& path, WindowGeometry& geometry) {
    std::string content,error; if(!read_storage_file(path,content,4096,error)) return false;
    WindowGeometry loaded;
    if(!parse_config_json(content,loaded,error) || !std::isfinite(loaded.x) || !std::isfinite(loaded.y) || !std::isfinite(loaded.width) || !std::isfinite(loaded.height)) return false;
    geometry=loaded; return true;
}

WindowGeometry fit_window_geometry(const WindowGeometry& requested, float width, float height) {
    width = (std::max)(1.0f, width); height = (std::max)(1.0f, height);
    WindowGeometry result = requested;
    const bool invalid = !std::isfinite(result.x) || !std::isfinite(result.y) || !std::isfinite(result.width) || !std::isfinite(result.height) ||
                         result.width < 200 || result.height < 150 || result.x < 0 || result.y < 0 || result.x >= width || result.y >= height ||
                         result.x + result.width > width + 1 || result.y + result.height > height + 1;
    if (invalid) {
        result.width = (std::min)(width, 1280.0f);
        result.height = (std::min)(height, 800.0f);
        result.x = (width - result.width) * 0.5f;
        result.y = (height - result.height) * 0.5f;
        result.maximized = false;
    }
    return result;
}

bool valid_hotkey(const Hotkey& hotkey) {
    if (hotkey.key < 1 || hotkey.key > 254) return false;
    switch (hotkey.key) {
    case VK_ESCAPE: case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
    case VK_MENU: case VK_LMENU: case VK_RMENU: case VK_LWIN: case VK_RWIN:
    case VK_PROCESSKEY: case VK_PACKET:
    case VK_LBUTTON: case VK_RBUTTON: case VK_MBUTTON: case VK_XBUTTON1: case VK_XBUTTON2:
        return false;
    default: break;
    }
    return !(hotkey.alt && (hotkey.key == VK_F4 || hotkey.key == VK_TAB));
}

bool valid_match_settings(const MatchSettings& settings) {
    return settings.candidate_seconds >= 1 && settings.candidate_seconds <= 300 &&
           settings.connect_seconds >= 1 && settings.connect_seconds <= 600 &&
           settings.loading_seconds >= 1 && settings.loading_seconds <= 600 &&
           settings.quality_seconds >= 1 && settings.quality_seconds <= 300 &&
           settings.cooldown_seconds >= 1 && settings.cooldown_seconds <= 3600 &&
           settings.max_ping_ms >= 1 && settings.max_ping_ms <= 5000 &&
           settings.max_loss_percent >= 1 && settings.max_loss_percent <= 100 &&
           settings.max_choke_percent >= 1 && settings.max_choke_percent <= 100;
}

namespace {
bool valid_app_settings(const AppSettings& settings) {
    const auto valid_panes=[](const std::array<float,3>& panes) { return std::all_of(panes.begin(),panes.end(),[](float v) { return std::isfinite(v) && v>0 && v<=10000; }); };
    return valid_hotkey(settings.hotkey) && settings.list_page_size>=1 && settings.list_page_size<=10000 && valid_match_settings(settings.matching) &&
        (!settings.background_compact || settings.background_running) &&
        settings.debug_log_lines>=100 && settings.debug_log_lines<=10000 &&
        settings.server_rate_limit_threshold>=1 && settings.server_rate_limit_threshold<=10000 &&
        settings.server_fetch_attempts>=1 && settings.server_fetch_attempts<=10000 &&
        settings.host_quality_seconds>=1 && settings.host_quality_seconds<=300 && valid_time_zone(settings.timezone_offset_minutes) &&
        std::isfinite(settings.room_width_ratio) && settings.room_width_ratio>=.15f && settings.room_width_ratio<=.85f &&
        std::isfinite(settings.room_players_ratio) && settings.room_players_ratio>=.15f && settings.room_players_ratio<=.85f &&
        std::isfinite(settings.channel_list_ratio) && settings.channel_list_ratio>=.15f && settings.channel_list_ratio<=.85f &&
        std::isfinite(settings.channel_details_ratio) && settings.channel_details_ratio>=.15f && settings.channel_details_ratio<=.85f &&
        settings.compact_placement.preset>=0 && settings.compact_placement.preset<=9 &&
        settings.compact_placement.x>=0 && settings.compact_placement.x<=100000 && settings.compact_placement.y>=0 && settings.compact_placement.y<=100000 &&
        valid_panes(settings.matching_panes) && valid_panes(settings.server_panes) &&
        valid_panes(settings.matching_left_panes) && valid_panes(settings.channel_panes) &&
        valid_panes(settings.hosting_panes) && valid_panes(settings.hosting_left_panes);
}
}

bool save_app_settings(const std::filesystem::path& path, const AppSettings& settings, SaveMode mode) {
    if(!valid_app_settings(settings)) return false;
    std::string error; return write_config_json(path,settings,error,mode);
}

bool load_app_settings(const std::filesystem::path& path, AppSettings& settings) {
    std::string content,error; if(!read_storage_file(path,content,65536,error)) return false;
    AppSettings loaded;
    if(!parse_config_json(content,loaded,error) || !valid_app_settings(loaded)) return false;
    settings=loaded; return true;
}

namespace {
bool valid_match_profile(const MatchProfile& profile, std::string& error) {
    if (!valid_search_options(profile.search, error) || profile.campaigns.size() > 256 ||
        profile.search.near_key.size() > 255 || profile.search.near_key.find('\0') != std::string::npos) return false;
    for (const auto& campaign : profile.campaigns)
        if (campaign.empty() || campaign.size() > 255 || campaign.find('\0') != std::string::npos) return false;
    return true;
}
bool valid_host_profile(const HostProfile& profile, std::string& error) {
    if(profile.server_source < 0 || profile.server_source > 3) return false;
    for(const auto& list : profile.other_servers) {
        if(list.size()>5000) return false;
        for(const auto& address:list) { std::uint32_t ip=0; std::uint16_t port=0; if(!parse_ipv4_endpoint(address,ip,port)) return false; }
    }
    SearchOptions options;
    options.mode = profile.mode;
    options.difficulty = profile.difficulty;
    return valid_search_options(options, error) && !profile.mode.empty() && !profile.difficulty.empty() &&
           !profile.host_campaign.empty() && profile.host_campaign.size() <= 255 && profile.host_campaign.find('\0') == std::string::npos &&
           (profile.server_type == "official" || profile.server_type == "dedicated" || profile.server_type == "local" || profile.server_type == "group") &&
           profile.chapter >= 1 && profile.chapter <= 250 && profile.group_servers.size() <= 5000 &&
           std::all_of(profile.group_servers.begin(), profile.group_servers.end(), [](const std::string& address) {
               std::uint32_t ip = 0; std::uint16_t port = 0; return parse_ipv4_endpoint(address, ip, port);
           });
}
}

bool save_match_profile(const std::filesystem::path& path, const MatchProfile& profile, std::string& error, SaveMode mode) {
    if(!valid_match_profile(profile,error)) { error="匹配配置无效。"; return false; }
    return write_config_json(path,profile,error,mode);
}

bool load_match_profile(const std::filesystem::path& path, MatchProfile& profile, std::string& error) {
    std::string content; if(!read_storage_file(path,content,1024*1024,error)) return false;
    MatchProfile loaded;
    if(!parse_config_json(content,loaded,error) || !valid_match_profile(loaded,error)) return false;
    profile=std::move(loaded); return true;
}

bool save_host_profile(const std::filesystem::path& path, const HostProfile& profile, std::string& error, SaveMode mode) {
    if(!valid_host_profile(profile,error)) { error="创建配置无效。"; return false; }
    return write_config_json(path,profile,error,mode);
}

bool load_host_profile(const std::filesystem::path& path, HostProfile& profile, std::string& error) {
    std::string content; if(!read_storage_file(path,content,1024*1024,error)) return false;
    HostProfile loaded;
    if(!parse_config_json(content,loaded,error) || !valid_host_profile(loaded,error)) return false;
    profile=std::move(loaded); return true;
}

}
