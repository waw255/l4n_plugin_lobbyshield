#pragma once
#include "core.h"
#include <filesystem>

namespace lobbyscreening {

struct FilterConfig {
    SearchOptions search;
    SearchOptions display;
    bool hide_invalid_counts = false;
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

struct AppSettings {
    Hotkey hotkey;
    bool show_debug = false;
};

bool ensure_default_config(const std::filesystem::path& directory, std::string& error);
bool save_filter_config(const std::filesystem::path& path, const FilterConfig& config, std::string& error, const std::string& source = {}, bool allow_draft = false);
bool load_filter_config(const std::filesystem::path& path, FilterConfig& config, std::string& error, std::string* source = nullptr, bool allow_draft = false);
bool same_filter_config(const FilterConfig& first, const FilterConfig& second);
bool config_filename(const std::string& name, std::filesystem::path& filename);
bool save_window_geometry(const std::filesystem::path& path, const WindowGeometry& geometry);
bool load_window_geometry(const std::filesystem::path& path, WindowGeometry& geometry);
WindowGeometry fit_window_geometry(const WindowGeometry& requested, float width, float height);
bool valid_hotkey(const Hotkey& hotkey);
bool save_app_settings(const std::filesystem::path& path, const AppSettings& settings);
bool load_app_settings(const std::filesystem::path& path, AppSettings& settings);

}
