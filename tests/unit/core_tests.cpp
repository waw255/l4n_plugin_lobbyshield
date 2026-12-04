#include "core/core.h"
#include "maps/installed_maps.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <windows.h>

using namespace lobbyscreening;

int wmain(int argc, wchar_t** argv) {
    Planner planner;
    planner.reset();
    Query first;
    assert(planner.next(first));
    assert(first.key() == Query{}.key());
    Batch batch;
    batch.status = "success";
    batch.query = first;
    batch.timestamp = "2026-01-01T00:00:00Z";
    batch.returned = 50;
    Lobby first_lobby;
    first_lobby.id = 1099511627788ULL;
    first_lobby.metadata = {{"Game:campaign", "custom_campaign"}, {"Members:numPlayers", "99"}, {"Members:numSlots", "8"}};
    batch.lobbies.push_back(first_lobby);
    planner.observe(batch);
    assert(planner.saturated() == 1);
    bool saw_campaign = false;
    bool saw_state = false;
    Query query;
    std::set<std::string> keys;
    while (planner.next(query)) {
        assert(keys.insert(query.key()).second);
        if (query.campaign == "custom_campaign") saw_campaign = true;
        if (query.state == "lobby") saw_state = true;
    }
    assert(saw_campaign && saw_state);
    SearchOptions constrained;
    constrained.mode = "coop";
    constrained.state = "playing";
    constrained.difficulty = "hard";
    constrained.result_limit = 10;
    planner.reset(constrained);
    bool game = false, finale = false;
    while (planner.next(query)) {
        assert(query.mode == "coop" && query.difficulty == "hard");
        assert(query.state == "game" || query.state == "finale");
        game |= query.state == "game";
        finale |= query.state == "finale";
        Batch split;
        split.query = query; split.status = "success"; split.returned = 10;
        split.lobbies.push_back(first_lobby);
        planner.observe(split);
    }
    assert(game && finale && planner.saturated() >= 2);
    planner.reset(constrained, {"L4D2C1", "missions/addon.txt"});
    std::set<std::string> searched_maps;
    while (planner.next(query)) {
        assert(query.campaign == "L4D2C1" || query.campaign == "missions/addon.txt");
        assert(query.campaign_key == (query.campaign == "L4D2C1" ? "Game:campaign" : "Game:MissionInfo:MissionFile"));
        searched_maps.insert(query.campaign);
        Batch observed;
        observed.query = query;
        observed.status = "success";
        observed.returned = 50;
        observed.lobbies.push_back(first_lobby);
        planner.observe(observed);
    }
    assert(searched_maps.size() == 2); // Selected maps remain scoped across partitions and observations.
    std::string validation_error;
    assert(valid_search_options(constrained, validation_error));
    constrained.result_limit = 51;
    assert(!valid_search_options(constrained, validation_error));
    constrained.result_limit = 10;
    constrained.use_near = true;
    assert(!valid_search_options(constrained, validation_error));
    constrained.near_key = "rank";
    assert(valid_search_options(constrained, validation_error));
    constrained.string_filters = {{true, std::string("bad\0key", 7), "value", 0}};
    assert(!valid_search_options(constrained, validation_error));
    constrained.string_filters = {{true, "key", std::string("bad\0value", 9), 0}};
    assert(!valid_search_options(constrained, validation_error));
    constrained.string_filters.clear();
    Lobby display_lobby;
    display_lobby.metadata = {{"Game:campaign", "L4D2C13"}, {"Game:state", "finale"}, {"Game:difficulty", "hard"}, {"Members:numPlayers", "99"}, {"Members:numSlots", "8"}};
    SearchOptions display;
    display.state = "playing"; display.difficulty = "hard"; display.campaign_filter = CampaignFilter::Official;
    assert(campaign_type(display_lobby) == CampaignType::Official);
    assert(campaign_name(display_lobby) == "刺骨寒溪");
    assert(matches_display(display_lobby, display, false, ""));
    assert(!matches_display(display_lobby, display, true, ""));
    display_lobby.metadata = {{"Game:campaign", "custom"}, {"Game:MissionInfo:MissionFile", "missions/l4d_custom.txt"}};
    assert(campaign_type(display_lobby) == CampaignType::Unknown);
    display = {}; display.campaign_filter = CampaignFilter::Addon;
    assert(!matches_display(display_lobby, display, false, ""));
    display_lobby.metadata.push_back({"Game:MissionInfo:BuiltIn", "0"});
    assert(matches_display(display_lobby, display, false, ""));
    display.campaign_filter = CampaignFilter::NotInstalled;
    assert(!matches_display(display_lobby, display, false, ""));
    display_lobby.install_state = InstallState::NotInstalled;
    assert(matches_display(display_lobby, display, false, ""));
    assert(install_state_from_evidence(true, false, true, false, 0) == InstallState::Installed);
    assert(install_state_from_evidence(false, false, true, true, 4) == InstallState::Installed);
    assert(install_state_from_evidence(false, true, true, true, 0) == InstallState::NotInstalled);
    assert(install_state_from_evidence(false, false, true, true, 0) == InstallState::Unknown);
    assert(install_state_from_evidence(false, true, true, false, 0) == InstallState::Unknown);
    assert(install_state_from_evidence(false, true, true, true, 1 | 16) == InstallState::Unknown);
    assert(install_state_from_evidence(false, true, true, true, 1) == InstallState::NotInstalled);
    const auto make_row = [](std::uint64_t id, const char* title, const char* state, const char* difficulty,
                             const char* players, const char* capacity) {
        Lobby lobby;
        lobby.id = id;
        lobby.metadata = {{"Game:MissionInfo:DisplayTitle", title}, {"Game:state", state},
                          {"Game:difficulty", difficulty}, {"Members:numPlayers", players}, {"Members:numSlots", capacity}};
        return make_lobby_list_row(lobby);
    };
    std::vector<LobbyListRow> rows = {
        make_row(10, "map2", "game", "easy", "10", "16"),
        make_row(2, "map10", "lobby", "normal", "2", "8"),
        make_row(3, "中文", "game", "hard", "2", "4"),
        make_row(4, "あ", "lobby", "impossible", "", ""),
        make_row(5, "😀", "lobby", "impossible", "invalid", "4")
    };
    const auto ids = [&]() {
        std::vector<std::uint64_t> result;
        for (const auto& row : rows) result.push_back(row.id);
        return result;
    };
    sort_lobby_rows(rows, LobbySortColumn::Campaign, false);
    assert((ids() == std::vector<std::uint64_t>{2, 10, 4, 3, 5}));
    sort_lobby_rows(rows, LobbySortColumn::Campaign, true);
    assert((ids() == std::vector<std::uint64_t>{5, 3, 4, 10, 2}));
    sort_lobby_rows(rows, LobbySortColumn::Players, false);
    assert((ids() == std::vector<std::uint64_t>{3, 2, 10, 5, 4}));
    sort_lobby_rows(rows, LobbySortColumn::Players, true);
    assert((ids() == std::vector<std::uint64_t>{10, 2, 3, 5, 4}));
    sort_lobby_rows(rows, LobbySortColumn::State, false);
    assert((ids() == std::vector<std::uint64_t>{2, 4, 5, 3, 10}));
    sort_lobby_rows(rows, LobbySortColumn::Difficulty, false);
    assert((ids() == std::vector<std::uint64_t>{4, 5, 2, 3, 10}));
    sort_lobby_rows(rows, LobbySortColumn::Id, true);
    assert((ids() == std::vector<std::uint64_t>{10, 5, 4, 3, 2}));
    rows.push_back(make_row(6, "negative", "lobby", "normal", "-1", "4"));
    sort_lobby_rows(rows, LobbySortColumn::Players, false);
    assert(rows.front().id == 6 && rows.front().players == -1);
    Lobby details;
    details.metadata = {{"Game:state", "game"}, {"Game:chapter", "3"}, {"Game:mode", "realism"}, {"Game:difficulty", "easy"}, {"Options:server", "group"}};
    const auto detail_row = make_lobby_list_row(details);
    assert(detail_row.state == "游戏中 - 第 3 章" && detail_row.difficulty == "写实/简单" && detail_row.server_type == "Steam 组");
    assert(server_type_name("official") == "Steam 官方" && server_type_name("listen") == "个人本地" && server_type_name("dedicated") == "云服务器");
    rows[0].server_type = "a"; rows[1].server_type = "z";
    sort_lobby_rows(rows, LobbySortColumn::Server, true);
    assert(rows.front().server_type >= rows.back().server_type);
    Batch exported;
    exported.query.options.distance = 3;
    exported.has_display_filter = true;
    exported.display_options.state = "playing";
    exported.display_options.campaign_filter = CampaignFilter::Addon;
    exported.display_text = "map";
    const auto exported_json = batch_json(exported);
    assert(exported_json.find("\"distance\":3") != std::string::npos);
    assert(exported_json.find("\"display_filter\":{\"campaign\":2,\"state\":\"playing\"") != std::string::npos);
    std::string tree("txt\0missions\0CustomMap\0", 23);
    tree.append(18, '\0');
    tree[tree.size() - 1] = tree[tree.size() - 2] = static_cast<char>(0xff);
    tree.append(3, '\0');
    std::string vpk(12, '\0');
    vpk[0] = 0x34; vpk[1] = 0x12; vpk[2] = static_cast<char>(0xaa); vpk[3] = 0x55; vpk[4] = 1; vpk[8] = static_cast<char>(tree.size());
    vpk += tree;
    std::istringstream vpk_input(vpk);
    std::set<std::string> missions;
    assert(read_vpk_missions(vpk_input, missions));
    assert(missions.count("missions/custommap.txt") == 1);
    std::istringstream broken(vpk.substr(0, vpk.size() - 2));
    assert(!read_vpk_missions(broken, missions));
    if (argc >= 2) {
        std::ifstream actual_file(std::filesystem::path(argv[1]), std::ios::binary);
        std::set<std::string> actual_missions;
        assert(actual_file && read_vpk_missions(actual_file, actual_missions));
        assert(actual_missions.count("missions/tumtara2015.txt") == 1);
        std::cout << "Real VPK mission index verified\n";
    }
    if (argc == 3) {
        InstalledMaps actual_maps;
        actual_maps.start(std::filesystem::path(argv[2]));
        for (int attempts = 0; attempts < 3000 && !actual_maps.finished(); ++attempts) Sleep(10);
        assert(actual_maps.finished());
        assert(actual_maps.contains("missions/tumtara2015.txt"));
        std::cout << "Real installation scan " << (actual_maps.complete() ? "complete" : "partial") << '\n';
    }
    wchar_t map_temp[MAX_PATH]{};
    assert(GetTempPathW(MAX_PATH, map_temp));
    const auto maps_path = std::filesystem::path(map_temp) / (L"LobbyScreeningMaps-" + std::to_wstring(GetCurrentProcessId()));
    const auto addons = maps_path / L"left4dead2" / L"addons";
    std::filesystem::create_directories(addons);
    {
        std::ofstream map_file(addons / L"custom.vpk", std::ios::binary);
        map_file.write(vpk.data(), static_cast<std::streamsize>(vpk.size()));
    }
    InstalledMaps maps;
    maps.start(maps_path);
    for (int attempts = 0; attempts < 500 && !maps.finished(); ++attempts) Sleep(10);
    assert(maps.finished() && maps.complete());
    assert(maps.contains("missions\\CustomMap.txt"));
    assert(!maps.contains("missions/absent.txt"));
    std::filesystem::remove_all(maps_path);
    Catalog catalog;
    catalog.merge(batch);
    batch.timestamp = "2026-01-01T00:00:01Z";
    batch.lobbies[0].metadata[1].second = "1";
    catalog.merge(batch);
    assert(catalog.records().size() == 1);
    assert(catalog.records().begin()->second.observations == 2);
    assert(catalog.records().begin()->second.lobby.value("members:numplayers") == "1");
    assert(catalog.records().begin()->second.lobby.value("missing").empty());
    const auto previous_record=catalog.records().begin()->second;
    auto refreshed_lobby=previous_record.lobby;refreshed_lobby.members=4;
    const auto revision_before_refresh=catalog.revision();
    assert(catalog.refresh(refreshed_lobby,"2026-01-01T00:00:02Z"));
    const auto& refreshed_record=catalog.records().begin()->second;
    assert(refreshed_record.lobby.members==4 && refreshed_record.observations==previous_record.observations);
    assert(refreshed_record.first_seen==previous_record.first_seen && refreshed_record.search_order==previous_record.search_order);
    assert(refreshed_record.last_seen=="2026-01-01T00:00:02Z" && catalog.revision()==revision_before_refresh+1);
    refreshed_lobby.id=0;assert(!catalog.refresh(refreshed_lobby,"ignored") && catalog.records().size()==1);
    assert(!timed_out(100, 25099, 25000));
    assert(timed_out(100, 25100, 25000));
    assert(!timed_out(100, 99, 25000));
    assert(ip_text(0x7f000001) == "127.0.0.1");
    std::uint32_t endpoint_ip = 0;
    std::uint16_t endpoint_port = 0;
    assert(parse_ipv4_endpoint("127.0.0.1:27015", endpoint_ip, endpoint_port));
    assert(endpoint_ip == 0x7f000001 && endpoint_port == 27015);
    assert(!parse_ipv4_endpoint("127.0.0.256:27015", endpoint_ip, endpoint_port));
    assert(!parse_ipv4_endpoint("127.0.0.1:65536", endpoint_ip, endpoint_port));
    assert(!parse_ipv4_endpoint("127.0.0.1:27015extra", endpoint_ip, endpoint_port));
    assert(!parse_ipv4_endpoint("0.0.0.0:27015", endpoint_ip, endpoint_port));
    assert(lobby_join_url(0).empty());
    assert(lobby_join_url(109775241268587389ULL) == L"steam://joinlobby/550/109775241268587389");
    HotkeyEdge hotkey;
    assert(!hotkey.update(false, true, true, false));
    assert(hotkey.update(true, true, true, false));
    assert(!hotkey.update(true, true, true, true));
    assert(!hotkey.update(true, true, true, false));
    assert(!hotkey.update(true, true, false, false));
    assert(hotkey.update(true, true, false, true));
    assert(!hotkey.update(true, false, false, false));
    batch.lobbies[0].metadata.push_back({"invalid", std::string("\xff", 1)});
    const std::string line = batch_json(batch);
    assert(line.find("\"steam_member_count\":null") != std::string::npos);
    assert(line.find("\"server\":null") != std::string::npos);
    assert(line.find("\"value_bytes_hex\":\"ff\"") != std::string::npos);
    assert(line.find("\"possibly_truncated\":true") != std::string::npos);
    wchar_t temp[MAX_PATH]{};
    assert(GetTempPathW(MAX_PATH, temp));
    const std::filesystem::path path = std::filesystem::path(temp) / (L"lobbyscreening-test-" + std::to_wstring(GetCurrentProcessId()) + L".jsonl");
    std::string error;
    assert(append_batch(path.wstring(), batch, error));
    assert(append_batch(path.wstring(), batch, error));
    std::ifstream file(path, std::ios::binary);
    std::string saved_first, saved_second;
    std::getline(file, saved_first);
    std::getline(file, saved_second);
    assert(saved_first == line && saved_second == line);
    file.close();
    std::filesystem::remove(path);
    std::cout << "core tests passed\n";
}
