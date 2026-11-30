#pragma once
#include <filesystem>
#include <functional>
#include <cstdint>
#include <istream>
#include <memory>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace lobbyscreening {

struct CampaignChapter {
    int number = 1;
    std::string map;
    std::string title;
};
struct CampaignInfo {
    std::string mission_file;
    std::string id;
    std::string title;
    std::string version;
    std::string author;
    std::filesystem::path source_file;
    std::string modified_local;
    std::map<std::string, std::vector<CampaignChapter>> chapters;
};
bool parse_campaign_info(const std::string& text, const std::string& mission, CampaignInfo& info);
const std::vector<CampaignChapter>* campaign_chapters(const CampaignInfo& info, const std::string& mode);
using VpkArchiveReader = std::function<bool(std::uint16_t, std::uint32_t, std::uint32_t, std::string&, std::filesystem::path&)>;
bool read_vpk_campaigns(std::istream& file, std::map<std::string, CampaignInfo>& campaigns, const VpkArchiveReader& external = {});
bool read_vpk_missions(std::istream& file, std::set<std::string>& missions);
std::string normalize_mission(std::string path);

// 后台扫描只读的 VPK/战役信息，通过共享 State 发布结果。
// 找到文件只代表本机存在，不代表附加地图已启用或能成功加载。
class InstalledMaps {
public:
    InstalledMaps();
    void start(const std::filesystem::path& game_root);
    bool contains(const std::string& mission) const;
    std::set<std::string> addon_missions() const;
    std::vector<CampaignInfo> addon_campaigns() const;
    std::vector<CampaignInfo> official_campaigns() const;
    bool complete() const;
    bool finished() const;
private:
    struct State;
    std::shared_ptr<State> state_;
};

}
