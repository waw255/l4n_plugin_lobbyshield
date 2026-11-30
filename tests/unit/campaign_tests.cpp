#include "maps/installed_maps.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <thread>
#include <chrono>
#include <windows.h>

using namespace lobbyscreening;
namespace {
void u16(std::string& text, unsigned value) { text.push_back(static_cast<char>(value)); text.push_back(static_cast<char>(value >> 8)); }
void u32(std::string& text, unsigned value) { u16(text, value & 65535); u16(text, value >> 16); }
std::string archive(const std::string& mission, std::size_t preload) {
    std::string tree = std::string("txt\0missions\0sample\0", 20);
    u32(tree, 0);
    u16(tree, static_cast<unsigned>(preload)); u16(tree, 0x7fff);
    u32(tree, 0); u32(tree, static_cast<unsigned>(mission.size() - preload)); u16(tree, 0xffff);
    tree += mission.substr(0, preload);
    tree.append(3, '\0');
    std::string header;
    u32(header, 0x55aa1234); u32(header, 1); u32(header, static_cast<unsigned>(tree.size()));
    return header + tree + mission.substr(preload);
}
}
int wmain(int argc, wchar_t** argv) {
    const std::string text = "\xef\xbb\xbf// test\n\"mission\" { \"Name\" \"AddonId\" \"DisplayTitle\" \"中文战役\" Version \"3.2\" Author \"测试作者\" modes { coop { 1 { Map map_one } } } }";
    CampaignInfo info;
    assert(parse_campaign_info(text, "Missions\\Sample.txt", info));
    assert(info.id == "AddonId" && info.title == "中文战役" && info.mission_file == "missions/sample.txt" && info.version == "3.2" && info.author == "测试作者");
    assert(info.chapters.at("coop").size() == 1 && info.chapters.at("coop")[0].map == "map_one" && info.chapters.at("coop")[0].number == 1);
    assert(parse_campaign_info("mission { Name chapters modes { coop { 3 { Map finale DisplayName 终章 } 1 { Map intro DisplayName #Localized } 0 { Map invalid } bad { Map ignored } 999 { Map ignored } 2 { DisplayName MissingMap } } survival { 1 { Map arena } } } }", "missions/chapters.txt", info));
    assert(info.chapters.at("coop").size() == 2 && info.chapters.at("coop")[0].number == 1 && info.chapters.at("coop")[0].title == "intro");
    assert(info.chapters.at("coop")[1].number == 3 && info.chapters.at("coop")[1].title == "终章" && info.chapters.at("survival")[0].map == "arena");
    assert(campaign_chapters(info, "realism") == campaign_chapters(info, "coop") && campaign_chapters(info, "SURVIVAL")->front().map == "arena");
    assert(!campaign_chapters(info, "scavenge"));
    const auto malformed_modes = std::string("mission { Name Example DisplayTitle \"广州增城\" Version 1 Author Maker modes { coop { 1 { Map first } }");
    assert(parse_campaign_info(malformed_modes, "missions/example.txt", info));
    assert(info.title == "广州增城" && info.id == "Example" && info.version == "1" && info.author == "Maker");
    assert(info.chapters.at("coop").size() == 1 && info.chapters.at("coop")[0].map == "first");
    assert(parse_campaign_info("mission { Name example DisplayTitle #UnresolvedToken }", "missions/example.txt", info) && info.title == "example");
    assert(!parse_campaign_info("mission { DisplayTitle NameOnly }", "missions/example.txt", info));
    assert(!parse_campaign_info("mission { Name \"unterminated }", "missions/example.txt", info));
    assert(!parse_campaign_info("mission { Name id ", "missions/example.txt", info));
    for (std::size_t preload : {std::size_t{0}, std::size_t{8}, text.size()}) {
        std::istringstream file(archive(text, preload));
        std::map<std::string, CampaignInfo> campaigns;
        assert(read_vpk_campaigns(file, campaigns));
        assert(campaigns.size() == 1 && campaigns.at("missions/sample.txt").title == "中文战役" && campaigns.at("missions/sample.txt").version == "3.2" && campaigns.at("missions/sample.txt").author == "测试作者");
    }
    std::istringstream broken(archive(text, 8).substr(0, 18));
    std::map<std::string, CampaignInfo> campaigns;
    assert(!read_vpk_campaigns(broken, campaigns));
    auto external_bytes = archive(text, 8);
    external_bytes[38] = 5; external_bytes[39] = 0; // Directory entry points into volume 005.
    std::istringstream external_file(external_bytes);
    const VpkArchiveReader external = [&](std::uint16_t volume, std::uint32_t offset, std::uint32_t length, std::string& bytes, std::filesystem::path& source) {
        assert(volume == 5 && offset == 0 && length == text.size() - 8);
        bytes = text.substr(8); source = L"sample_005.vpk"; return true;
    };
    assert(read_vpk_campaigns(external_file, campaigns, external) && campaigns.at("missions/sample.txt").source_file == L"sample_005.vpk");
    const auto fixture = std::filesystem::temp_directory_path() / (L"LobbyScreeningCampaign-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(fixture / L"left4dead2" / L"addons");
    const auto write_archive = [&](const std::filesystem::path& path, const std::string& content) {
        std::ofstream output(path, std::ios::binary); const auto bytes = archive(content, 8); output.write(bytes.data(), bytes.size());
    };
    write_archive(fixture / L"left4dead2" / L"addons" / L"sample.vpk", malformed_modes);
    write_archive(fixture / L"left4dead2" / L"pak01_dir.vpk", text);
    std::filesystem::create_directories(fixture / L"update");
    write_archive(fixture / L"update" / L"pak01_dir.vpk", "mission { Name UpdateCampaign modes { coop { 1 { Map update_map } } } }");
    InstalledMaps scanned; scanned.start(fixture);
    for (int attempt = 0; attempt < 500 && !scanned.finished(); ++attempt) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    assert(scanned.finished() && !scanned.addon_campaigns().empty() && !scanned.official_campaigns().empty());
    bool found_update = false;
    for (const auto& campaign : scanned.official_campaigns()) if (campaign.id == "UpdateCampaign") found_update = campaign.chapters.at("coop")[0].map == "update_map";
    assert(found_update);
    assert(scanned.addon_campaigns().front().title == "广州增城" && !scanned.addon_campaigns().front().modified_local.empty());
    assert(scanned.addon_campaigns().front().source_file == fixture / L"left4dead2" / L"addons" / L"sample.vpk");
    std::filesystem::remove_all(fixture);
    if (argc == 3 && std::wstring(argv[1]) == L"--installed") {
        InstalledMaps installed; installed.start(argv[2]);
        for (int attempt = 0; attempt < 1000 && !installed.finished(); ++attempt) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        assert(installed.finished());
        std::cout << "Official campaigns: " << installed.official_campaigns().size() << '\n';
        for (const auto& list : {installed.official_campaigns(), installed.addon_campaigns()}) for (const auto& item : list) {
            if (item.id == "L4D2C1" || item.id.find("Zengcheng") == 0) {
                std::cout << item.id << " : " << item.title << " | " << item.version << " | " << item.author << " | " << item.modified_local << '\n';
                for (const auto& mode : item.chapters) {
                    std::cout << "  " << mode.first << ": " << mode.second.size() << " chapters";
                    if (!mode.second.empty()) std::cout << " (" << mode.second.front().map << " ... " << mode.second.back().map << ")";
                    std::cout << '\n';
                }
            }
        }
    }
    if (argc == 2) {
        std::ifstream file(std::filesystem::path(argv[1]), std::ios::binary);
        assert(file && read_vpk_campaigns(file, campaigns) && !campaigns.empty());
        for (const auto& item : campaigns) std::cout << item.second.id << " : " << item.second.title << " | " << item.second.version << " | " << item.second.author << '\n';
    }
    std::cout << "Campaign text, names, VPK payload and preload checks passed\n";
}
