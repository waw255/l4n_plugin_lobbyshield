#include "config.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <windows.h>

namespace lobbyscreening {
namespace {

bool atomic_write(const std::filesystem::path& path, const std::string& content, std::string& error) {
    std::error_code filesystem_error;
    std::filesystem::create_directories(path.parent_path(), filesystem_error);
    if (filesystem_error) { error = "无法创建配置目录。"; return false; }
    auto temporary = path;
    temporary += L".tmp-" + std::to_wstring(GetCurrentProcessId());
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output || !output.write(content.data(), static_cast<std::streamsize>(content.size())) || !output.flush()) {
            error = "无法写入配置文件。";
            std::filesystem::remove(temporary, filesystem_error);
            return false;
        }
    }
    if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = "无法保存配置文件。";
        std::filesystem::remove(temporary, filesystem_error);
        return false;
    }
    error.clear();
    return true;
}

bool valid_config(const FilterConfig& config, std::string& error) {
    if (!valid_search_options(config.search, error)) return false;
    const auto& display = config.display;
    if (static_cast<int>(display.campaign_filter) < 0 || static_cast<int>(display.campaign_filter) > 4 ||
        (display.state != "" && display.state != "lobby" && display.state != "playing") ||
        (display.difficulty != "" && display.difficulty != "easy" && display.difficulty != "normal" && display.difficulty != "hard" && display.difficulty != "impossible") || config.keyword.size() > 255) {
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
    const auto path = directory / L"default.cfg";
    const bool exists = std::filesystem::exists(path, filesystem_error);
    if (filesystem_error) { error = "无法检查默认配置文件。"; return false; }
    if (exists) { error.clear(); return true; }
    return save_filter_config(path, FilterConfig{}, error);
}

bool save_filter_config(const std::filesystem::path& path, const FilterConfig& config, std::string& error) {
    if (!valid_config(config, error)) return false;
    const auto& search = config.search;
    std::ostringstream output;
    output << "version 1\nmode " << std::quoted(search.mode) << "\nstate " << std::quoted(search.state)
           << "\ndifficulty " << std::quoted(search.difficulty) << "\ndistance " << search.distance
           << "\nresult_limit " << search.result_limit << "\navailable_slots " << search.available_slots
           << "\nnear " << search.use_near << ' ' << std::quoted(search.near_key) << ' ' << search.near_value << '\n';
    for (const auto& filter : search.string_filters)
        output << "string " << filter.enabled << ' ' << filter.comparison << ' ' << std::quoted(filter.key) << ' ' << std::quoted(filter.value) << '\n';
    for (const auto& filter : search.numerical_filters)
        output << "number " << filter.enabled << ' ' << filter.comparison << ' ' << std::quoted(filter.key) << ' ' << filter.value << '\n';
    output << "display_campaign " << static_cast<int>(config.display.campaign_filter)
           << "\ndisplay_state " << std::quoted(config.display.state) << "\ndisplay_difficulty " << std::quoted(config.display.difficulty)
           << "\nhide_invalid " << config.hide_invalid_counts << "\nkeyword " << std::quoted(config.keyword) << '\n';
    return atomic_write(path, output.str(), error);
}

bool load_filter_config(const std::filesystem::path& path, FilterConfig& config, std::string& error) {
    std::error_code filesystem_error;
    const auto length = std::filesystem::file_size(path, filesystem_error);
    if (filesystem_error || length > 256 * 1024) { error = "配置文件不存在或过大。"; return false; }
    std::ifstream input(path, std::ios::binary);
    if (!input) { error = "无法打开配置文件。"; return false; }
    FilterConfig loaded;
    std::string line;
    bool version_seen = false;
    while (std::getline(input, line)) {
        std::istringstream value(line);
        std::string key;
        if (!(value >> key) || key[0] == '#') continue;
        if (key == "version") { int version = 0; value >> version; version_seen = version == 1; }
        else if (key == "mode") value >> std::quoted(loaded.search.mode);
        else if (key == "state") value >> std::quoted(loaded.search.state);
        else if (key == "difficulty") value >> std::quoted(loaded.search.difficulty);
        else if (key == "distance") value >> loaded.search.distance;
        else if (key == "result_limit") value >> loaded.search.result_limit;
        else if (key == "available_slots") value >> loaded.search.available_slots;
        else if (key == "near") value >> loaded.search.use_near >> std::quoted(loaded.search.near_key) >> loaded.search.near_value;
        else if (key == "string") {
            StringFilter filter;
            value >> filter.enabled >> filter.comparison >> std::quoted(filter.key) >> std::quoted(filter.value);
            loaded.search.string_filters.push_back(std::move(filter));
        } else if (key == "number") {
            NumericalFilter filter;
            value >> filter.enabled >> filter.comparison >> std::quoted(filter.key) >> filter.value;
            loaded.search.numerical_filters.push_back(std::move(filter));
        } else if (key == "display_campaign") { int campaign = 0; value >> campaign; loaded.display.campaign_filter = static_cast<CampaignFilter>(campaign); }
        else if (key == "display_state") value >> std::quoted(loaded.display.state);
        else if (key == "display_difficulty") value >> std::quoted(loaded.display.difficulty);
        else if (key == "hide_invalid") value >> loaded.hide_invalid_counts;
        else if (key == "keyword") value >> std::quoted(loaded.keyword);
        else continue;
        if (value.fail()) { error = "配置文件格式无效。"; return false; }
    }
    if (!version_seen || !valid_config(loaded, error)) { if (error.empty()) error = "配置文件版本不支持。"; return false; }
    config = std::move(loaded);
    error.clear();
    return true;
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
    filename = wide + L".cfg";
    return true;
}

bool save_window_geometry(const std::filesystem::path& path, const WindowGeometry& geometry) {
    std::ostringstream output;
    output << geometry.x << ' ' << geometry.y << ' ' << geometry.width << ' ' << geometry.height << ' ' << geometry.maximized << '\n';
    std::string error;
    return atomic_write(path, output.str(), error);
}

bool load_window_geometry(const std::filesystem::path& path, WindowGeometry& geometry) {
    std::ifstream input(path);
    WindowGeometry loaded;
    if (!(input >> loaded.x >> loaded.y >> loaded.width >> loaded.height >> loaded.maximized)) return false;
    if (!std::isfinite(loaded.x) || !std::isfinite(loaded.y) || !std::isfinite(loaded.width) || !std::isfinite(loaded.height)) return false;
    geometry = loaded;
    return true;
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

}
