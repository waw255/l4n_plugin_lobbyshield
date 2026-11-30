#include "maps/installed_maps.h"
#include "core/time_format.h"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>
#include <cstdio>
#include <windows.h>

namespace lobbyscreening {
namespace {

std::uint32_t u32(const unsigned char* data) {
    return static_cast<std::uint32_t>(data[0]) | (static_cast<std::uint32_t>(data[1]) << 8) |
           (static_cast<std::uint32_t>(data[2]) << 16) | (static_cast<std::uint32_t>(data[3]) << 24);
}

bool cstring(const std::vector<unsigned char>& data, std::size_t& position, std::string& value) {
    value.clear();
    while (position < data.size() && data[position]) {
        if (value.size() >= 4096) return false;
        value.push_back(static_cast<char>(data[position++]));
    }
    if (position >= data.size()) return false;
    ++position;
    return true;
}

void campaign_source(CampaignInfo& info, const std::filesystem::path& path) {
    info.source_file = path;
    WIN32_FILE_ATTRIBUTE_DATA attributes{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes)) {
        ULARGE_INTEGER value{}; value.LowPart = attributes.ftLastWriteTime.dwLowDateTime; value.HighPart = attributes.ftLastWriteTime.dwHighDateTime;
        if (value.QuadPart >= 116444736000000000ULL) info.modified_local = timestamp_from_epoch(static_cast<std::int64_t>((value.QuadPart - 116444736000000000ULL) / 10000000));
    }
}

void scan_archive_details(const std::filesystem::path& path, std::map<std::string, CampaignInfo>& details) {
    std::ifstream file(path, std::ios::binary);
    std::map<std::string, CampaignInfo> found;
    const VpkArchiveReader external = [&path](std::uint16_t archive, std::uint32_t offset, std::uint32_t length, std::string& bytes, std::filesystem::path& source) {
        auto stem = path.stem().wstring();
        if (stem.size() < 4 || stem.compare(stem.size() - 4, 4, L"_dir") != 0) return false;
        wchar_t suffix[24]{}; swprintf_s(suffix, L"_%03u.vpk", static_cast<unsigned int>(archive));
        source = path.parent_path() / (stem.substr(0, stem.size() - 4) + suffix);
        std::ifstream volume(source, std::ios::binary);
        if (!volume || length > 1024 * 1024) return false;
        bytes.resize(length);
        return static_cast<bool>(volume.seekg(offset).read(bytes.data(), length));
    };
    if (!file || !read_vpk_campaigns(file, found, external)) return;
    for (auto& entry : found) {
        const auto source = entry.second.source_file.empty() ? path : entry.second.source_file;
        campaign_source(entry.second, source); details[entry.first] = std::move(entry.second);
    }
}

void scan_loose(const std::filesystem::path& directory, std::set<std::string>& missions, bool& complete,
                std::map<std::string, CampaignInfo>* details = nullptr) {
    std::error_code error;
    if (!std::filesystem::exists(directory, error)) { if (error) complete = false; return; }
    std::filesystem::recursive_directory_iterator it(directory, std::filesystem::directory_options::none, error), end;
    if (error) { complete = false; return; }
    for (; it != end; it.increment(error)) {
        if (error) { complete = false; break; }
        if (it.depth() > 5) { it.disable_recursion_pending(); complete = false; continue; }
        if (!it->is_regular_file(error)) { if (error) { complete = false; error.clear(); } continue; }
        auto relative = std::filesystem::relative(it->path(), directory, error);
        if (error) { complete = false; error.clear(); continue; }
        auto path = normalize_mission("missions/" + relative.generic_u8string());
        if (path.size() >= 4 && path.compare(path.size() - 4, 4, ".txt") == 0) {
            missions.insert(path);
            if (details) {
                const auto size = std::filesystem::file_size(it->path(), error);
                if (!error && size <= 1024 * 1024) {
                    std::ifstream file(it->path(), std::ios::binary);
                    std::string text(static_cast<std::size_t>(size), '\0');
                    CampaignInfo info;
                    if (file.read(text.data(), static_cast<std::streamsize>(text.size())) && parse_campaign_info(text, path, info)) {
                        campaign_source(info, it->path());
                        (*details)[path] = std::move(info);
                    }
                }
                if (!details->count(path)) {
                    CampaignInfo info;
                    info.mission_file = path;
                    info.title = relative.stem().u8string();
                    campaign_source(info, it->path());
                    (*details)[path] = std::move(info);
                }
                error.clear();
            }
        }
    }
}

void scan_addons(const std::filesystem::path& directory, std::set<std::string>& missions, bool& complete, bool scan_folders,
                 std::map<std::string, CampaignInfo>& details) {
    std::error_code error;
    if (!std::filesystem::exists(directory, error)) { if (error) complete = false; return; }
    std::filesystem::directory_iterator it(directory, std::filesystem::directory_options::none, error), end;
    if (error) { complete = false; return; }
    for (; it != end; it.increment(error)) {
        if (error) { complete = false; break; }
        const auto path = it->path();
        if (scan_folders && it->is_directory(error)) {
            if (path.filename() != L"workshop" && path.filename() != L"disabled") scan_loose(path / L"missions", missions, complete, &details);
        } else if (it->is_regular_file(error)) {
            std::string filename = normalize_mission(path.filename().u8string());
            if (filename.size() < 4 || filename.compare(filename.size() - 4, 4, ".vpk") != 0) continue;
            if (filename.size() >= 8 && filename[filename.size() - 8] == '_' &&
                std::isdigit(static_cast<unsigned char>(filename[filename.size() - 7])) &&
                std::isdigit(static_cast<unsigned char>(filename[filename.size() - 6])) &&
                std::isdigit(static_cast<unsigned char>(filename[filename.size() - 5]))) continue;
            std::ifstream file(path, std::ios::binary);
            std::set<std::string> found;
            if (!file || !read_vpk_missions(file, found)) complete = false;
            else {
                missions.insert(found.begin(), found.end());
                scan_archive_details(path, details);
                for (const auto& mission : found) if (!details.count(mission)) {
                    CampaignInfo info;
                    info.mission_file = mission;
                    info.title = std::filesystem::u8path(mission).stem().u8string();
                    campaign_source(info, path);
                    details[mission] = std::move(info);
                }
            }
        }
        if (error) { complete = false; error.clear(); }
    }
}

}

std::string normalize_mission(std::string path) {
    for (char& character : path) {
        if (character == '\\') character = '/';
        else if (character >= 'A' && character <= 'Z') character = static_cast<char>(character - 'A' + 'a');
    }
    while (path.size() > 2 && path[0] == '.' && path[1] == '/') path.erase(0, 2);
    return path;
}

bool read_vpk_missions(std::istream& file, std::set<std::string>& missions) {
    unsigned char header[28]{};
    if (!file.read(reinterpret_cast<char*>(header), 12)) return false;
    const auto version = u32(header + 4);
    const auto size = u32(header + 8);
    if (u32(header) != 0x55aa1234 || (version != 1 && version != 2) || size == 0 || size > 32 * 1024 * 1024) return false;
    if (version == 2 && !file.read(reinterpret_cast<char*>(header + 12), 16)) return false;
    std::vector<unsigned char> tree(size);
    if (!file.read(reinterpret_cast<char*>(tree.data()), size)) return false;
    std::set<std::string> found;
    std::size_t position = 0;
    std::string extension, directory, filename;
    while (true) {
        if (!cstring(tree, position, extension)) return false;
        if (extension.empty()) break;
        while (true) {
            if (!cstring(tree, position, directory)) return false;
            if (directory.empty()) break;
            while (true) {
                if (!cstring(tree, position, filename)) return false;
                if (filename.empty()) break;
                if (tree.size() - position < 18) return false;
                const std::size_t preload = tree[position + 4] | (static_cast<std::size_t>(tree[position + 5]) << 8);
                if (tree[position + 16] != 0xff || tree[position + 17] != 0xff || tree.size() - position - 18 < preload) return false;
                position += 18 + preload;
                const auto name = normalize_mission(directory + "/" + filename + "." + extension);
                if (name.compare(0, 9, "missions/") == 0 && name.size() >= 4 && name.compare(name.size() - 4, 4, ".txt") == 0) found.insert(name);
            }
        }
    }
    missions.insert(found.begin(), found.end());
    return true;
}

struct InstalledMaps::State {
    mutable std::mutex mutex;
    std::set<std::string> missions;
    std::set<std::string> addon_missions;
    std::map<std::string, CampaignInfo> addon_details;
    std::map<std::string, CampaignInfo> official_details;
    bool started = false;
    bool finished = false;
    bool complete = false;
};

InstalledMaps::InstalledMaps() : state_(std::make_shared<State>()) {}

void InstalledMaps::start(const std::filesystem::path& game_root) {
    auto state = state_;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (state->started) return;
        state->started = true;
    }
    std::thread([state, game_root] {
        std::set<std::string> missions;
        std::set<std::string> addon_missions;
        std::map<std::string, CampaignInfo> details;
        std::map<std::string, CampaignInfo> official_details;
        bool complete = true;
        try {
            const auto game = game_root / L"left4dead2";
            if (!std::filesystem::is_directory(game)) complete = false;
            else {
                for (const auto* folder : {L"left4dead2", L"left4dead2_dlc1", L"left4dead2_dlc2", L"left4dead2_dlc3", L"update"}) {
                    const auto package = game_root / folder;
                    scan_archive_details(package / L"pak01_dir.vpk", official_details);
                    scan_loose(package / L"missions", missions, complete, &official_details);
                }
                scan_addons(game / L"addons", addon_missions, complete, true, details);
                scan_addons(game / L"addons" / L"workshop", addon_missions, complete, false, details);
                missions.insert(addon_missions.begin(), addon_missions.end());
            }
        } catch (...) { complete = false; }
        std::lock_guard<std::mutex> lock(state->mutex);
        state->missions = std::move(missions);
        state->addon_missions = std::move(addon_missions);
        state->addon_details = std::move(details);
        state->official_details = std::move(official_details);
        state->complete = complete;
        state->finished = true;
    }).detach();
}

bool InstalledMaps::contains(const std::string& mission) const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->missions.count(normalize_mission(mission)) != 0;
}

std::set<std::string> InstalledMaps::addon_missions() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->addon_missions;
}

std::vector<CampaignInfo> InstalledMaps::addon_campaigns() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    std::vector<CampaignInfo> result;
    result.reserve(state_->addon_details.size());
    for (const auto& item : state_->addon_details) result.push_back(item.second);
    return result;
}

std::vector<CampaignInfo> InstalledMaps::official_campaigns() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    std::vector<CampaignInfo> result;
    for (const auto& item : state_->official_details) result.push_back(item.second);
    return result;
}

bool InstalledMaps::complete() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->finished && state_->complete;
}

bool InstalledMaps::finished() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->finished;
}

}
