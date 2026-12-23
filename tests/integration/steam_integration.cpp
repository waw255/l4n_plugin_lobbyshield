#include "steam/steam.h"
#include "storage/config.h"
#include <array>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <windows.h>

namespace {
std::uint64_t fake_time = 1000;
std::uint64_t clock_now() { return fake_time; }

std::map<std::wstring, std::uintmax_t> directory_contents(const std::filesystem::path& path) {
    std::map<std::wstring, std::uintmax_t> result;
    std::error_code error;
    if (!std::filesystem::exists(path, error)) return result;
    for (const auto& entry : std::filesystem::directory_iterator(path))
        if (entry.is_regular_file()) result.emplace(entry.path().filename().wstring(), entry.file_size());
    return result;
}
}

int wmain(int argc, wchar_t** argv) {
    assert(argc == 2);
    HMODULE steam = LoadLibraryW(argv[1]);
    assert(steam);
    auto pump = reinterpret_cast<void (__cdecl*)()>(GetProcAddress(steam, "FakeSteamPump"));
    auto fail = reinterpret_cast<void (__cdecl*)()>(GetProcAddress(steam, "FakeSteamFail"));
    auto checked = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(steam, "FakeSteamCheckedRequests"));
    auto filters_ok = reinterpret_cast<bool (__cdecl*)()>(GetProcAddress(steam, "FakeSteamFiltersOk"));
    auto requests = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(steam, "FakeSteamRequests"));
    auto set_scenario = reinterpret_cast<void (__cdecl*)(int)>(GetProcAddress(steam, "FakeSteamSetScenario"));
    auto has_string = reinterpret_cast<bool (__cdecl*)(const char*, const char*, int)>(GetProcAddress(steam, "FakeSteamHasString"));
    auto has_number = reinterpret_cast<bool (__cdecl*)(const char*, int, int)>(GetProcAddress(steam, "FakeSteamHasNumber"));
    assert(pump && fail && checked && filters_ok && requests && set_scenario && has_string && has_number);
    lobbyscreening::Controller controller(clock_now);
    const auto sessions = std::filesystem::path(lobbyscreening::data_directory());
    const auto files_before = directory_contents(sessions);
    assert(!controller.debug_logging() && controller.log_path().empty());
    assert(controller.start(false));
    controller.tick();
    pump();
    controller.tick();
    assert(controller.catalog().records().size() == 50);
    assert(controller.log_path().empty());
    fake_time += 2000;
    controller.tick();
    pump();
    controller.tick();
    assert(controller.catalog().records().size() == 65);
    assert(controller.catalog().records().at(30).observations == 2);
    fake_time += 2000;
    controller.tick();
    assert(controller.waiting());
    const auto requests_before_stop = requests();
    controller.stop();
    pump();
    controller.tick();
    fake_time += 60000;
    controller.tick();
    assert(!controller.running() && !controller.waiting() && requests() == requests_before_stop);
    assert(directory_contents(sessions) == files_before);
    assert(controller.set_debug_logging(true));
    const auto log_path = controller.log_path();
    assert(!log_path.empty() && std::filesystem::exists(log_path));
    const auto config_path = std::filesystem::path(lobbyscreening::config_directory());
    const auto plugins = std::filesystem::path(lobbyscreening::plugin_directory());
    assert(config_path == plugins / L"LobbyScreening" / L"user" / L"screening");
    assert(std::filesystem::path(lobbyscreening::local_directory()) == plugins / L"LobbyScreening" / L"local");
    assert(std::filesystem::path(lobbyscreening::data_directory()) == plugins / L"LobbyScreening" / L"log");
    assert(std::filesystem::path(log_path).parent_path() == sessions);
    lobbyscreening::SearchOptions options;
    options.distance = 3;
    options.result_limit = 37;
    options.available_slots = 2;
    options.string_filters = {{true, "custom_string", "value", 3}, {false, "disabled_string", "bad", 0}, {true, "custom_second", "other", 0}};
    options.numerical_filters = {{true, "custom_number", 8, -2}, {false, "disabled_number", 99, 0}, {true, "custom_second_number", 3, 1}};
    options.use_near = true; options.near_key = "near_number"; options.near_value = 42;
    assert(controller.start(false, options));
    controller.tick();
    pump();
    controller.tick();
    assert(controller.catalog().records().size() == 37);
    assert(controller.saturated() == 1);
    fake_time += 2000;
    controller.tick();
    pump();
    controller.tick();
    assert(controller.catalog().records().size() == 62);
    assert(checked() == 2 && filters_ok());
    assert(controller.set_debug_logging(false));
    const auto saved_size = std::filesystem::file_size(log_path); // Disabling drains the ordered append buffer.
    fake_time += 2000;
    controller.tick();
    fail();
    controller.tick();
    assert(std::filesystem::file_size(log_path) == saved_size);
    assert(controller.log_path().empty());
    fake_time += 5000;
    controller.tick();
    assert(controller.waiting());
    fake_time += 25000;
    controller.tick();
    assert(!controller.waiting());
    assert(std::filesystem::file_size(log_path) == saved_size);
    controller.stop();
    std::ifstream log(log_path, std::ios::binary);
    const std::string contents((std::istreambuf_iterator<char>(log)), std::istreambuf_iterator<char>());
    assert(contents.find("\"status\":\"search_start\"") != std::string::npos);
    assert(contents.find("\"key\":\"custom_second\"") != std::string::npos);
    assert(contents.find("disabled_string") == std::string::npos);
    assert(contents.find("disabled_number") == std::string::npos);
    log.close();
    std::filesystem::remove(log_path);

    set_scenario(1);
    lobbyscreening::SearchOptions fixture;
    fixture.mode = "coop";
    fixture.state = "lobby";
    fixture.difficulty = "normal";
    const std::array<int, 6> comparisons = {-2, -1, 0, 1, 2, 3};
    const std::array<std::set<std::uint64_t>, 6> string_results = {{{1001, 1002, 1003}, {1001}, {1002, 1003}, {1004}, {1002, 1003, 1004}, {1001, 1004}}};
    const std::array<std::set<std::uint64_t>, 6> number_results = {{{1001, 1002}, {1001}, {1002}, {1003, 1004}, {1002, 1003, 1004}, {1001, 1003, 1004}}};
    for (std::size_t index = 0; index < comparisons.size(); ++index) {
        for (bool numeric : {false, true}) {
            controller.reset_for_config();
            auto filtered = fixture;
            if (numeric) filtered.numerical_filters = {{true, "case_count", 2, comparisons[index]}, {false, "disabled_number", 8, 0}};
            else filtered.string_filters = {{true, "case_tag", "beta", comparisons[index]}, {false, "disabled_string", "bad", 0}};
            assert(controller.start(false, filtered));
            controller.tick();
            assert(controller.waiting());
            if (numeric) {
                assert(has_number("case_count", 2, comparisons[index]));
                assert(!has_number("disabled_number", 8, 0));
            } else {
                assert(has_string("case_tag", "beta", comparisons[index]));
                assert(!has_string("disabled_string", "bad", 0));
            }
            pump();
            controller.tick();
            std::set<std::uint64_t> actual;
            for (const auto& entry : controller.catalog().records()) actual.insert(entry.first);
            assert(actual == (numeric ? number_results[index] : string_results[index]));
        }
    }

    const auto configs = std::filesystem::temp_directory_path() / (L"LobbyScreeningSwitch-" + std::to_wstring(GetCurrentProcessId()));
    const auto first_path = configs / L"first.cfg";
    const auto second_path = configs / L"second.cfg";
    lobbyscreening::FilterConfig first_config, second_config, loaded;
    first_config.search = fixture;
    first_config.search.string_filters = {{true, "case_tag", "alpha", 0}};
    first_config.search.numerical_filters = {{true, "case_count", 2, -2}};
    second_config.search = fixture;
    second_config.search.string_filters = {{true, "case_tag", "beta", 0}, {false, "disabled_string", "bad", 0}};
    second_config.search.numerical_filters = {{true, "case_count", 3, 2}};
    std::string error;
    assert(lobbyscreening::save_filter_config(first_path, first_config, error));
    assert(lobbyscreening::save_filter_config(second_path, second_config, error));
    assert(lobbyscreening::load_filter_config(first_path, loaded, error));
    controller.reset_for_config();
    assert(controller.start(true, loaded.search));
    controller.tick();
    pump();
    controller.tick();
    assert(controller.catalog().records().size() == 1 && controller.catalog().records().count(1001) == 1);
    fake_time += 2000;
    controller.tick();
    assert(controller.waiting());
    assert(lobbyscreening::load_filter_config(second_path, loaded, error));
    assert(lobbyscreening::same_filter_config(loaded, second_config));
    controller.reset_for_config();
    assert(!controller.running() && controller.waiting() && controller.catalog().records().empty());
    pump();
    controller.tick();
    assert(!controller.waiting() && controller.catalog().records().empty() && controller.batches() == 0);
    assert(controller.start(false, loaded.search));
    controller.tick();
    assert(has_string("case_tag", "beta", 0) && has_number("case_count", 3, 2));
    assert(!has_string("case_tag", "alpha", 0) && !has_string("disabled_string", "bad", 0));
    pump();
    controller.tick();
    assert(controller.catalog().records().size() == 1 && controller.catalog().records().count(1003) == 1);
    fake_time += 2000;
    controller.tick();
    assert(controller.waiting());
    pump();
    assert(!controller.waiting());
    controller.reset_for_config();
    controller.tick();
    assert(controller.catalog().records().empty() && controller.batches() == 0);

    assert(controller.start(true, first_config.search));
    controller.tick();
    pump();
    controller.tick();
    fake_time += 2000;
    controller.tick();
    assert(controller.waiting());
    controller.clear_results();
    pump();
    controller.tick();
    assert(controller.catalog().records().empty());
    controller.reset_for_config();
    if (controller.waiting()) { pump(); controller.tick(); }

    // Near-value filters change Steam's order and selected subset, without
    // discarding other values. The catalog must preserve that callback order.
    auto near_options = fixture;
    near_options.use_near = true; near_options.near_key = "case_count";
    for (int target : {1, 4}) {
        near_options.near_value = target;
        controller.reset_for_config();
        assert(controller.start(false, near_options, {"L4D2C1"}));
        controller.tick(); pump(); controller.tick();
        const auto& records = controller.catalog().records();
        assert(records.size() == 4);
        for (std::uint64_t id = 1001; id <= 1004; ++id)
            assert(records.at(id).search_order == (target == 1 ? id - 1000 : 1005 - id));
    }
    near_options.result_limit = 2;
    controller.reset_for_config();
    assert(controller.start(false, near_options, {"L4D2C1"}));
    controller.tick(); pump(); controller.tick();
    assert(controller.catalog().records().size() == 2);
    assert(controller.catalog().records().at(1004).search_order == 1);
    assert(controller.catalog().records().at(1003).search_order == 2);

    // Only the channel increases its round pause: 5, 10, ... 120 seconds.
    // Fixed campaigns keep this fixture to one Steam request per round.
    controller.reset_for_config(); controller.use_increasing_round_delay(true);
    assert(controller.start(true, fixture, {"L4D2C1"}));
    controller.tick();
    for (unsigned int round = 1; round <= 26; ++round) {
        assert(controller.waiting()); pump(); controller.tick();
        const auto delay = (std::min)(120u, round * 5);
        assert(!controller.waiting() && controller.round_delay_seconds() == delay);
        const auto count_before = requests();
        fake_time += delay * 1000 - 1; controller.tick();
        assert(requests() == count_before && !controller.waiting());
        ++fake_time; controller.tick();
        assert(requests() == count_before + 1 && controller.waiting());
    }
    controller.stop(); pump(); controller.tick(); controller.reset_for_config();
    assert(controller.start(true, fixture, {"L4D2C1"}) && controller.round_delay_seconds() == 0);
    controller.stop();
    lobbyscreening::Controller matching(clock_now);
    assert(matching.start(true, fixture, {"L4D2C1"})); matching.tick();
    for (int round = 0; round < 2; ++round) {
        pump(); matching.tick(); assert(matching.round_delay_seconds() == 5);
        fake_time += 5000; matching.tick(); assert(matching.waiting());
    }
    matching.stop(); pump(); matching.tick();
    controller.reset_for_config();
    assert(controller.start(false,fixture,{"L4D2C1","L4D2C2"})); controller.tick(); pump(); controller.tick();
    const auto before_next_batch=requests();
    fake_time+=1499; controller.tick();
    assert(requests()==before_next_batch && !controller.waiting());
    ++fake_time; controller.tick();
    assert(requests()==before_next_batch+1 && controller.waiting());
    controller.stop(); pump(); controller.tick();
    // Channel searches accumulate by ID for this process, including lobbies
    // absent from a later response; matching's default reset behavior stays above.
    lobbyscreening::Controller history(clock_now, nullptr, true);
    auto history_options = fixture;
    history_options.string_filters = {{true, "case_tag", "alpha", 0}};
    assert(history.start(false, history_options, {"L4D2C1"}));
    history.tick(); pump(); history.tick(); history.stop();
    assert(history.catalog().records().size() == 1);
    const auto remembered = history.catalog().records().at(1001);
    history_options.string_filters = {{true, "case_tag", "beta", 0}};
    assert(history.start(false, history_options, {"L4D2C1"}));
    assert(history.catalog().records().count(1001));
    history.tick(); pump(); history.tick(); history.stop();
    assert(history.catalog().records().size() == 3 && history.catalog().records().count(1001));
    assert(history.catalog().records().at(1001).first_seen == remembered.first_seen &&
           history.catalog().records().at(1001).observations == remembered.observations);
    history_options.string_filters = {{true, "case_tag", "zeta", 0}};
    assert(history.start(true, history_options, {"L4D2C1"}));
    history.tick(); pump(); history.tick();
    assert(history.catalog().records().size() == 4);
    fake_time += 5000; history.tick(); pump(); history.tick(); history.stop();
    assert(history.catalog().records().size() == 4 && history.catalog().records().at(1004).observations == 2);
    history.clear_results();
    assert(history.catalog().records().empty());
    assert(history.start(false, history_options, {"L4D2C1"}));
    history.tick(); pump(); history.tick(); history.stop();
    assert(history.catalog().records().size() == 1 && history.catalog().records().count(1004));
    lobbyscreening::Controller next_process(clock_now, nullptr, true);
    assert(next_process.catalog().records().empty()); // No disk-backed history.
    std::filesystem::remove_all(configs);
    FreeLibrary(steam);
    std::cout << "Steam filters, configuration switching and logging integration passed\n";
}
