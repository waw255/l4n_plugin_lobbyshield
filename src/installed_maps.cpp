#include "installed_maps.h"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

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

void scan_loose(const std::filesystem::path& directory, std::set<std::string>& missions, bool& complete) {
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
        if (path.size() >= 4 && path.compare(path.size() - 4, 4, ".txt") == 0) missions.insert(path);
    }
}

void scan_addons(const std::filesystem::path& directory, std::set<std::string>& missions, bool& complete, bool scan_folders) {
    std::error_code error;
    if (!std::filesystem::exists(directory, error)) { if (error) complete = false; return; }
    std::filesystem::directory_iterator it(directory, std::filesystem::directory_options::none, error), end;
    if (error) { complete = false; return; }
    for (; it != end; it.increment(error)) {
        if (error) { complete = false; break; }
        const auto path = it->path();
        if (scan_folders && it->is_directory(error)) {
            if (path.filename() != L"workshop" && path.filename() != L"disabled") scan_loose(path / L"missions", missions, complete);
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
            else missions.insert(found.begin(), found.end());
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
        bool complete = true;
        try {
            const auto game = game_root / L"left4dead2";
            if (!std::filesystem::is_directory(game)) complete = false;
            else {
                scan_loose(game / L"missions", missions, complete);
                scan_addons(game / L"addons", missions, complete, true);
                scan_addons(game / L"addons" / L"workshop", missions, complete, false);
            }
        } catch (...) { complete = false; }
        std::lock_guard<std::mutex> lock(state->mutex);
        state->missions = std::move(missions);
        state->complete = complete;
        state->finished = true;
    }).detach();
}

bool InstalledMaps::contains(const std::string& mission) const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->missions.count(normalize_mission(mission)) != 0;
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
