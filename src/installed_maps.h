#pragma once
#include <filesystem>
#include <istream>
#include <memory>
#include <set>
#include <string>

namespace lobbyscreening {

bool read_vpk_missions(std::istream& file, std::set<std::string>& missions);
std::string normalize_mission(std::string path);

class InstalledMaps {
public:
    InstalledMaps();
    void start(const std::filesystem::path& game_root);
    bool contains(const std::string& mission) const;
    bool complete() const;
    bool finished() const;
private:
    struct State;
    std::shared_ptr<State> state_;
};

}
