#include "steam.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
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
    assert(pump && fail && checked && filters_ok && requests);
    lobbyscreening::Controller controller(clock_now);
    const auto sessions = std::filesystem::path(lobbyscreening::data_directory()) / L"sessions";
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
    assert(config_path == plugins / L"LobbyScreening" / L"cfg");
    assert(std::filesystem::path(lobbyscreening::data_directory()) == plugins.parent_path() / L"LobbyScreening");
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
    const auto saved_size = std::filesystem::file_size(log_path);
    assert(controller.set_debug_logging(false));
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
    FreeLibrary(steam);
    std::cout << "Steam filter, stop and logging integration passed\n";
}
