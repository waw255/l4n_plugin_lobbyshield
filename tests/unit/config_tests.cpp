#include "storage/config.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <windows.h>

using namespace lobbyscreening;

int main() {
    wchar_t temp[MAX_PATH]{};
    assert(GetTempPathW(MAX_PATH, temp));
    const auto directory = std::filesystem::path(temp) / (L"LobbyScreeningConfig-" + std::to_wstring(GetCurrentProcessId()));
    const auto path = directory / L"cfg" / L"test.json";
    std::string error;
    assert(ensure_default_config(directory / L"cfg", error));
    assert(std::filesystem::exists(directory / L"cfg" / L"default.json"));
    FilterConfig original;
    original.search.mode = "coop";
    original.search.state = "playing";
    original.search.string_filters = {{true, "Game:campaign", "地图\"\\A", 3}, {false, "", "ignored", 0}};
    original.search.numerical_filters = {{true, "Members:numPlayers", 8, -2}, {false, "", 99, 0}};
    original.search.use_near = true;
    original.search.near_key = "rank";
    original.search.near_value = 4;
    original.display.campaign_filter = CampaignFilter::Addon;
    original.display.state = "lobby";
    original.hide_invalid_counts = true;
    original.verify_entry = true;
    original.keyword = "战役";
    assert(save_filter_config(path, original, error));
    FilterConfig loaded;
    assert(load_filter_config(path, loaded, error));
    assert(same_filter_config(original, loaded));
    assert(loaded.verify_entry);
    loaded.verify_entry=false; assert(!same_filter_config(original,loaded)); loaded.verify_entry=true;
    FilterConfig default_screening; assert(load_filter_config(directory/L"cfg"/L"default.json",default_screening,error) && !default_screening.verify_entry);
    const auto last_path = directory / L"cfg" / L"last.json";
    std::string source;
    assert(save_filter_config(last_path, original, error, "test.json", true));
    FilterConfig remembered;
    assert(load_filter_config(last_path, remembered, error, &source, true));
    assert(source == "test.json" && same_filter_config(original, remembered));
    assert(save_filter_config(last_path, original, error, {}, true));
    assert(load_filter_config(last_path, remembered, error, &source, true));
    assert(source.empty() && same_filter_config(original, remembered));
    FilterConfig draft = original;
    draft.search.string_filters.push_back({});
    draft.search.result_limit = 0;
    assert(!save_filter_config(directory / L"invalid-draft.json", draft, error));
    assert(save_filter_config(last_path, draft, error, {}, true));
    assert(!load_filter_config(last_path, remembered, error));
    assert(load_filter_config(last_path, remembered, error, &source, true));
    assert(source.empty() && same_filter_config(draft, remembered));
    loaded.search.string_filters[0].value = "other";
    assert(!same_filter_config(original, loaded));
    loaded.search.string_filters[0].value = original.search.string_filters[0].value;
    loaded.keyword = "different";
    assert(!same_filter_config(original, loaded));
    loaded.keyword = original.keyword;
    assert(same_filter_config(original, loaded));
    assert(loaded.search.mode == "coop" && loaded.search.state == "playing");
    assert(loaded.search.string_filters.size() == 2 && loaded.search.string_filters[0].value == "地图\"\\A");
    assert(!loaded.search.string_filters[1].enabled && loaded.search.string_filters[1].key.empty());
    assert(loaded.search.numerical_filters.size() == 2 && loaded.search.numerical_filters[0].comparison == -2);
    assert(loaded.search.use_near && loaded.search.near_key == "rank" && loaded.search.near_value == 4);
    assert(loaded.display.campaign_filter == CampaignFilter::Addon && loaded.display.state == "lobby");
    assert(loaded.hide_invalid_counts && loaded.keyword == "战役");
    const auto default_path = directory / L"cfg" / L"default.json";
    assert(save_filter_config(default_path, original, error));
    assert(ensure_default_config(directory / L"cfg", error));
    FilterConfig existing_default;
    assert(load_filter_config(default_path, existing_default, error));
    assert(existing_default.keyword == "战役");
    loaded.search.mode = "unknown";
    assert(!save_filter_config(directory / L"invalid.json", loaded, error));
    loaded.search.mode = "coop";
    std::filesystem::path filename;
    assert(config_filename("合作模式", filename) && filename == L"合作模式.json");
    for (const char* invalid : {"", "../escape", "default", "last", "CON", "LPT2.txt", "bad.", "bad:name"}) assert(!config_filename(invalid, filename));
    {
        std::ofstream bad(directory / L"bad.json");
        bad << "version 1\nstring 1 0\n";
    }
    assert(!load_filter_config(directory / L"bad.json", loaded, error));
    assert(loaded.keyword == "战役");
    FilterConfig replacement;
    replacement.search.numerical_filters = {{true, "count", 2, 1}};
    const auto replacement_path = directory / L"replacement.json";
    assert(save_filter_config(replacement_path, replacement, error));
    assert(load_filter_config(replacement_path, loaded, error));
    assert(same_filter_config(replacement, loaded));
    assert(loaded.search.string_filters.empty() && loaded.keyword.empty() && !loaded.search.use_near);
    WindowGeometry geometry{100, 50, 900, 600, false};
    assert(save_window_geometry(directory / L"window.json", geometry));
    WindowGeometry saved;
    assert(load_window_geometry(directory / L"window.json", saved));
    assert(saved.x == 100 && saved.width == 900);
    const auto valid = fit_window_geometry(saved, 1920, 1080);
    assert(valid.x == 100 && valid.width == 900);
    const auto offscreen = fit_window_geometry({2000, 10, 900, 600, true}, 1920, 1080);
    assert(offscreen.x >= 0 && offscreen.x + offscreen.width <= 1920 && !offscreen.maximized);
    const auto smaller = fit_window_geometry({0, 0, 1900, 1000, false}, 800, 600);
    assert(smaller.width <= 800 && smaller.height <= 600);
    AppSettings settings;
    assert(valid_hotkey(settings.hotkey) && settings.hotkey.key == VK_F10 && settings.hotkey.shift && !settings.show_debug);
    settings.hotkey = {VK_F8, true, false, true};
    settings.show_debug = true;
    assert(settings.debug_log_lines==1500);
    assert(settings.server_rate_limit_threshold==50);
    assert(settings.server_fetch_attempts==2);
    assert(!settings.background_running && !settings.background_compact);
    settings.background_running=settings.background_compact=true;
    settings.server_fetch_attempts=7;
    settings.server_rate_limit_threshold=37;
    settings.debug_log_lines=2400;
    const auto settings_path = directory / L"settings.json";
    assert(save_app_settings(settings_path, settings));
    AppSettings loaded_settings;
    assert(load_app_settings(settings_path, loaded_settings));
    assert(loaded_settings.hotkey.key == VK_F8 && loaded_settings.hotkey.control && loaded_settings.hotkey.shift && loaded_settings.show_debug);
    assert(loaded_settings.debug_log_lines==2400);
    assert(loaded_settings.server_rate_limit_threshold==37);
    assert(loaded_settings.server_fetch_attempts==7);
    assert(loaded_settings.background_running && loaded_settings.background_compact);
    { // Existing settings without this field still use the default log limit.
      std::ifstream input(settings_path);
      std::string legacy((std::istreambuf_iterator<char>(input)),std::istreambuf_iterator<char>());
      const auto start=legacy.find("\"debug_log_lines\"");assert(start!=std::string::npos);
      const auto end=legacy.find(',',start);assert(end!=std::string::npos);
      legacy.erase(start,end-start+1);
      const auto threshold_start=legacy.find("\"server_rate_limit_threshold\"");assert(threshold_start!=std::string::npos);
      const auto threshold_end=legacy.find(',',threshold_start);assert(threshold_end!=std::string::npos);
      legacy.erase(threshold_start,threshold_end-threshold_start+1);
      const auto attempts_start=legacy.find("\"server_fetch_attempts\"");assert(attempts_start!=std::string::npos);
      const auto attempts_end=legacy.find(',',attempts_start);assert(attempts_end!=std::string::npos);
      legacy.erase(attempts_start,attempts_end-attempts_start+1);
      for(const char* key:{"background_running","background_compact"}) {
        const auto begin=legacy.find(std::string("\"")+key+"\"");assert(begin!=std::string::npos);
        const auto finish=legacy.find(',',begin);assert(finish!=std::string::npos);
        legacy.erase(begin,finish-begin+1);
      }
      const auto legacy_path=directory/L"settings-before-debug-log.json";
      {std::ofstream output(legacy_path);output<<legacy;}
      AppSettings defaults;assert(load_app_settings(legacy_path,defaults) && defaults.debug_log_lines==1500 && defaults.server_rate_limit_threshold==50 && defaults.server_fetch_attempts==2);
      assert(!defaults.background_running && !defaults.background_compact);
    }
    settings.debug_log_lines=99;assert(!save_app_settings(settings_path,settings));
    settings.debug_log_lines=10001;assert(!save_app_settings(settings_path,settings));
    settings.debug_log_lines=2400;
    settings.server_rate_limit_threshold=0;assert(!save_app_settings(settings_path,settings));
    settings.server_rate_limit_threshold=10001;assert(!save_app_settings(settings_path,settings));
    for(int count:{1,10000}) {settings.server_rate_limit_threshold=count;assert(save_app_settings(directory/L"rate-limit.json",settings));}
    settings.server_rate_limit_threshold=37;
    settings.server_fetch_attempts=0;assert(!save_app_settings(settings_path,settings));
    settings.server_fetch_attempts=10001;assert(!save_app_settings(settings_path,settings));
    for(int count:{1,10000}) {settings.server_fetch_attempts=count;assert(save_app_settings(directory/L"fetch-attempts.json",settings));}
    settings.server_fetch_attempts=7;
    settings.background_running=false;
    assert(!save_app_settings(directory/L"invalid-background.json",settings));
    settings.background_compact=false;
    assert(save_app_settings(directory/L"no-background.json",settings));
    settings.hotkey = {VK_ESCAPE, false, false, false};
    assert(!save_app_settings(settings_path, settings));
    settings.hotkey = {VK_F4, false, true, false};
    assert(!valid_hotkey(settings.hotkey));
    assert(load_app_settings(settings_path, loaded_settings) && loaded_settings.hotkey.key == VK_F8);
    { std::ofstream invalid_settings(settings_path); invalid_settings << "version 1\nhotkey 27 0 0 0\nshow_debug 1\n"; }
    assert(!load_app_settings(settings_path, loaded_settings) && loaded_settings.hotkey.key == VK_F8);
    settings.hotkey = Hotkey{};
    settings.matching.candidate_seconds = 17;
    settings.matching.max_ping_ms = 250;
    settings.timezone_offset_minutes=330; settings.matching_panes={2,3,4}; settings.server_panes={4,1,1};
    settings.matching_left_panes={3,2,1}; settings.channel_panes={3,1,2};
    assert(save_app_settings(settings_path, settings));
    assert(load_app_settings(settings_path, loaded_settings));
    assert(loaded_settings.matching.candidate_seconds == 17 && loaded_settings.matching.max_ping_ms == 250 && loaded_settings.timezone_offset_minutes==330 && loaded_settings.matching_panes[2]==4);
    assert(loaded_settings.matching_left_panes==settings.matching_left_panes && loaded_settings.channel_panes==settings.channel_panes);
    settings.matching.quality_seconds = 0;
    assert(!save_app_settings(settings_path, settings));
    MatchProfile match_profile;
    match_profile.auto_join=true;
    match_profile.search.mode = "realism";
    match_profile.search.difficulty = "hard";
    match_profile.search.state = "lobby";
    match_profile.search.distance = 3;
    match_profile.search.result_limit = 37;
    match_profile.search.available_slots = 2;
    match_profile.search.string_filters = {{true, "Game:campaign", "地图\"\\A", 3}, {false, "", "关闭的条件", 0}};
    match_profile.search.numerical_filters = {{true, "Members:numPlayers", 4, -2}, {false, "disabled_number", 999, 1}};
    match_profile.search.use_near = true;
    match_profile.search.near_key = "rank";
    match_profile.search.near_value = 42;
    match_profile.campaigns = {"L4D2C4", "missions/中文.txt"};
    const auto match_path = directory / L"user" / L"matching" / L"测试.json";
    assert(save_match_profile(match_path, match_profile, error));
    MatchProfile loaded_match;
    assert(load_match_profile(match_path, loaded_match, error));
    assert(same_search_options(loaded_match.search, match_profile.search) && loaded_match.campaigns == match_profile.campaigns && loaded_match.auto_join);
    FilterConfig channel_unchanged;
    assert(load_filter_config(path, channel_unchanged, error) && same_filter_config(channel_unchanged, original));
    match_profile.search.state = "invalid";
    assert(!save_match_profile(match_path, match_profile, error));
    assert(load_match_profile(match_path, loaded_match, error) && loaded_match.search.state == "lobby");
    HostProfile host;
    host.host_campaign = "AddonId";
    host.difficulty = "impossible";
    host.server_type = "local";
    host.chapter = 3;
    host.group_servers = {"127.0.0.1:27015", "1.2.3.4:27016"};
    const auto host_path = directory / L"user" / L"hosting" / L"测试.json";
    assert(save_host_profile(host_path, host, error));
    HostProfile loaded_host;
    assert(load_host_profile(host_path, loaded_host, error) && loaded_host.host_campaign == "AddonId" && loaded_host.server_type == "local" && loaded_host.chapter == 3 && loaded_host.group_servers == host.group_servers);
    host.server_source=2; host.other_servers[1]={"10.1.2.3:27018"}; host.auto_close=false; host.observe_quality=true;
    assert(save_host_profile(host_path,host,error) && load_host_profile(host_path,loaded_host,error));
    assert(loaded_host.server_source==2 && loaded_host.other_servers[1]==host.other_servers[1] && !loaded_host.auto_close && loaded_host.observe_quality);
    host.server_source=4; assert(!save_host_profile(host_path,host,error)); host.server_source=2;
    MatchProfile compact_profile; assert(compact_profile.auto_close);
    compact_profile.compact_on_match=true; compact_profile.auto_join=true; compact_profile.auto_close=false;
    assert(save_match_profile(match_path,compact_profile,error)); MatchProfile compact_loaded;
    assert(load_match_profile(match_path,compact_loaded,error) && compact_loaded.compact_on_match && compact_loaded.auto_join && !compact_loaded.auto_close);
    // Existing JSON profiles use the enabled default when the new option is absent.
    { std::ofstream(match_path) << R"({"schema":1,"type":"matching","search":{}})"; }
    assert(load_match_profile(match_path,compact_loaded,error) && compact_loaded.auto_close);
    { std::ofstream(match_path) << R"({"schema":1,"type":"matching","search":{},"auto_close":"false"})"; }
    assert(!load_match_profile(match_path,compact_loaded,error) && compact_loaded.auto_close);
    assert(save_match_profile(match_path,loaded_match,error));
    AppSettings quality_settings; quality_settings.host_quality_seconds=27; assert(save_app_settings(directory/L"quality.json",quality_settings));
    AppSettings quality_loaded; assert(load_app_settings(directory/L"quality.json",quality_loaded) && quality_loaded.host_quality_seconds==27);
    assert(quality_loaded.double_click_join && quality_loaded.list_page_size==1000);
    quality_settings.double_click_join=false; quality_settings.list_page_size=3;
    assert(save_app_settings(directory/L"quality.json",quality_settings) && load_app_settings(directory/L"quality.json",quality_loaded));
    assert(!quality_loaded.double_click_join && quality_loaded.list_page_size==3);
    quality_settings.list_page_size=0; assert(!save_app_settings(directory/L"quality.json",quality_settings)); quality_settings.list_page_size=1000;
    quality_settings.host_quality_seconds=0; assert(!save_app_settings(directory/L"quality.json",quality_settings));
    assert(!load_match_profile(host_path, loaded_match, error) && loaded_match.search.state == "lobby");
    assert(!load_host_profile(match_path, loaded_host, error) && loaded_host.host_campaign == "AddonId");
    for (const int chapter : {0, -1, 251}) {
        host.chapter = chapter;
        assert(!save_host_profile(host_path, host, error));
    }
    host.chapter = 3;
    host.server_type = "invalid";
    assert(!save_host_profile(host_path, host, error));
    const auto unsupported=directory/L"unsupported.cfg";
    { std::ofstream(unsupported)<<"version 1\nmode \"coop\"\n"; }
    assert(!load_filter_config(unsupported,loaded,error));
    assert(!load_match_profile(unsupported,loaded_match,error));
    assert(!load_host_profile(unsupported,loaded_host,error));
    assert(!load_app_settings(unsupported,loaded_settings));
    assert(!load_window_geometry(unsupported,saved));
    settings=AppSettings{}; assert(settings.compact_placement.preset==8);
    settings.compact_placement={9,123,456};
    assert(save_app_settings(settings_path,settings) && load_app_settings(settings_path,loaded_settings));
    assert(loaded_settings.compact_placement.preset==9 && loaded_settings.compact_placement.x==123 && loaded_settings.compact_placement.y==456);
    settings.compact_placement.preset=10; assert(!save_app_settings(settings_path,settings));
    settings.compact_placement.preset=8;
    assert(settings.room_width_ratio==.5f && settings.room_players_ratio==.5f);
    settings.room_width_ratio=.65f; settings.room_players_ratio=.35f;
    assert(save_app_settings(settings_path,settings) && load_app_settings(settings_path,loaded_settings));
    assert(loaded_settings.room_width_ratio==.65f && loaded_settings.room_players_ratio==.35f);
    settings.room_width_ratio=0; assert(!save_app_settings(settings_path,settings));
    settings=AppSettings{};
    settings.matching_panes={2,3,4}; settings.hosting_panes={5,6,7};
    settings.matching_left_panes={8,9,10}; settings.hosting_left_panes={11,12,13};
    settings.channel_list_ratio=.6f;
    assert(save_app_settings(settings_path,settings) && load_app_settings(settings_path,loaded_settings));
    assert(loaded_settings.matching_panes==settings.matching_panes && loaded_settings.hosting_panes==settings.hosting_panes);
    assert(loaded_settings.matching_left_panes==settings.matching_left_panes && loaded_settings.hosting_left_panes==settings.hosting_left_panes);
    assert(loaded_settings.channel_list_ratio==.6f);
    settings.hosting_panes[0]=0; assert(!save_app_settings(settings_path,settings)); settings.hosting_panes[0]=1;
    settings.channel_list_ratio=1; assert(!save_app_settings(settings_path,settings)); settings.channel_list_ratio=.75f;
    settings.compact_placement={9,-1,0}; assert(!save_app_settings(settings_path,settings));
    settings.compact_placement={9,0,100001}; assert(!save_app_settings(settings_path,settings));
    std::filesystem::remove_all(directory);
    std::cout << "Configuration and window geometry passed\n";
}
