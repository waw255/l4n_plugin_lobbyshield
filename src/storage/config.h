#pragma once
#include "core/core.h"
#include "core/type_filter.h"
#include "storage/storage.h"
#include "core/window_placement.h"
#include <filesystem>
#include <array>

namespace lobbyscreening {

// 配置数据与持久化入口。手动保存立即写入，自动记忆使用 Deferred 合并保存。
struct FilterConfig {
    SearchOptions search;
    SearchOptions display;
    bool hide_invalid_counts = false;
    bool verify_entry = false;
    bool fetch_server_data = false;
    bool hide_without_server_data = false;
    bool type_filters_enabled = false;
    std::vector<TypedFilterRule> type_filters;
    std::string keyword;
};

struct WindowGeometry {
    float x = 0, y = 0, width = 0, height = 0;
    bool maximized = false;
};

struct Hotkey {
    int key = 0x79;
    bool control = false;
    bool alt = false;
    bool shift = true;
};

struct MatchSettings {
    int candidate_seconds = 30;
    int connect_seconds = 20;
    int loading_seconds = 30;
    int quality_seconds = 10;
    int cooldown_seconds = 30;
    int max_ping_ms = 200;
    int max_loss_percent = 20;
    int max_choke_percent = 30;
};

struct AppSettings {
    Hotkey hotkey;
    bool show_debug = false;
    bool background_running = false;
    bool background_compact = false;
    int debug_log_lines = 1500;
    int server_rate_limit_threshold = 50;
    int server_fetch_attempts = 2;
    bool double_click_join = true;
    int list_page_size = 1000;
    MatchSettings matching;
    int host_quality_seconds = 10;
    int timezone_offset_minutes = 480;
    std::array<float,3> matching_panes{1,1,1};
    std::array<float,3> hosting_panes{1,1,1};
    std::array<float,3> server_panes{2,1,1};
    std::array<float,3> matching_left_panes{2,1,1};
    std::array<float,3> hosting_left_panes{2,1,1};
    std::array<float,3> channel_panes{.44f,.30f,.26f};
    float channel_list_ratio = .75f;
    float channel_details_ratio = 2.f/3.f;
    float room_width_ratio = .5f;
    float room_players_ratio = .5f;
    CompactPlacement compact_placement;
};

struct MatchProfile {
    MatchProfile() { search.mode = "coop"; search.available_slots = 1; }
    SearchOptions search;
    std::vector<std::string> campaigns;
    bool auto_join = false;
    bool compact_on_match = false;
    bool auto_close = true;
};

struct HostProfile {
    std::string mode = "coop";
    std::string difficulty = "normal";
    std::string host_campaign = "L4D2C1";
    std::string server_type = "official";
    int chapter = 1;
    std::vector<std::string> group_servers;
    std::array<std::vector<std::string>,3> other_servers;
    int server_source = 0;
    bool auto_close = true;
    bool observe_quality = false;
};

bool ensure_default_config(const std::filesystem::path& directory, std::string& error);
bool save_filter_config(const std::filesystem::path& path, const FilterConfig& config, std::string& error, const std::string& source = {}, bool allow_draft = false, SaveMode mode = SaveMode::Immediate);
bool load_filter_config(const std::filesystem::path& path, FilterConfig& config, std::string& error, std::string* source = nullptr, bool allow_draft = false);
bool same_filter_config(const FilterConfig& first, const FilterConfig& second);
bool config_filename(const std::string& name, std::filesystem::path& filename);
bool save_window_geometry(const std::filesystem::path& path, const WindowGeometry& geometry, SaveMode mode = SaveMode::Immediate);
bool load_window_geometry(const std::filesystem::path& path, WindowGeometry& geometry);
WindowGeometry fit_window_geometry(const WindowGeometry& requested, float width, float height);
bool valid_hotkey(const Hotkey& hotkey);
bool save_app_settings(const std::filesystem::path& path, const AppSettings& settings, SaveMode mode = SaveMode::Immediate);
bool load_app_settings(const std::filesystem::path& path, AppSettings& settings);
bool valid_match_settings(const MatchSettings& settings);
bool save_match_profile(const std::filesystem::path& path, const MatchProfile& profile, std::string& error, SaveMode mode = SaveMode::Immediate);
bool load_match_profile(const std::filesystem::path& path, MatchProfile& profile, std::string& error);
bool save_host_profile(const std::filesystem::path& path, const HostProfile& profile, std::string& error, SaveMode mode = SaveMode::Immediate);
bool load_host_profile(const std::filesystem::path& path, HostProfile& profile, std::string& error);

}
