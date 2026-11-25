#include "config.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <windows.h>

using namespace lobbyscreening;

int main() {
    wchar_t temp[MAX_PATH]{};
    assert(GetTempPathW(MAX_PATH, temp));
    const auto directory = std::filesystem::path(temp) / (L"LobbyScreeningConfig-" + std::to_wstring(GetCurrentProcessId()));
    const auto path = directory / L"cfg" / L"test.cfg";
    std::string error;
    assert(ensure_default_config(directory / L"cfg", error));
    assert(std::filesystem::exists(directory / L"cfg" / L"default.cfg"));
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
    original.keyword = "战役";
    assert(save_filter_config(path, original, error));
    FilterConfig loaded;
    assert(load_filter_config(path, loaded, error));
    assert(loaded.search.mode == "coop" && loaded.search.state == "playing");
    assert(loaded.search.string_filters.size() == 2 && loaded.search.string_filters[0].value == "地图\"\\A");
    assert(!loaded.search.string_filters[1].enabled && loaded.search.string_filters[1].key.empty());
    assert(loaded.search.numerical_filters.size() == 2 && loaded.search.numerical_filters[0].comparison == -2);
    assert(loaded.search.use_near && loaded.search.near_key == "rank" && loaded.search.near_value == 4);
    assert(loaded.display.campaign_filter == CampaignFilter::Addon && loaded.display.state == "lobby");
    assert(loaded.hide_invalid_counts && loaded.keyword == "战役");
    const auto default_path = directory / L"cfg" / L"default.cfg";
    assert(save_filter_config(default_path, original, error));
    assert(ensure_default_config(directory / L"cfg", error));
    FilterConfig existing_default;
    assert(load_filter_config(default_path, existing_default, error));
    assert(existing_default.keyword == "战役");
    loaded.search.mode = "unknown";
    assert(!save_filter_config(directory / L"invalid.cfg", loaded, error));
    loaded.search.mode = "coop";
    std::filesystem::path filename;
    assert(config_filename("合作模式", filename) && filename == L"合作模式.cfg");
    for (const char* invalid : {"", "../escape", "default", "last", "CON", "LPT2.txt", "bad.", "bad:name"}) assert(!config_filename(invalid, filename));
    {
        std::ofstream bad(directory / L"bad.cfg");
        bad << "version 1\nstring 1 0\n";
    }
    assert(!load_filter_config(directory / L"bad.cfg", loaded, error));
    assert(loaded.keyword == "战役");
    WindowGeometry geometry{100, 50, 900, 600, false};
    assert(save_window_geometry(directory / L"window.cfg", geometry));
    WindowGeometry saved;
    assert(load_window_geometry(directory / L"window.cfg", saved));
    assert(saved.x == 100 && saved.width == 900);
    const auto valid = fit_window_geometry(saved, 1920, 1080);
    assert(valid.x == 100 && valid.width == 900);
    const auto offscreen = fit_window_geometry({2000, 10, 900, 600, true}, 1920, 1080);
    assert(offscreen.x >= 0 && offscreen.x + offscreen.width <= 1920 && !offscreen.maximized);
    const auto smaller = fit_window_geometry({0, 0, 1900, 1000, false}, 800, 600);
    assert(smaller.width <= 800 && smaller.height <= 600);
    std::filesystem::remove_all(directory);
    std::cout << "Configuration and window geometry passed\n";
}
