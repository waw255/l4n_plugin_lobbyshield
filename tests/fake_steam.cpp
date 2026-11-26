#include "steam.h"
#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {
using lobbyscreening::SteamCallResult;
SteamCallResult* callback = nullptr;
std::uint64_t active_call = 0;
std::uint64_t next_call = 1;
int player_count = 0;
std::string state_filter;
std::uint32_t count = 0;
int distance = -1, result_limit = -1, slots = -1, near_value = 0, total_requests = 0;
std::vector<lobbyscreening::StringFilter> string_filters;
std::vector<lobbyscreening::NumericalFilter> numerical_filters;
std::string near_key;
int checked_requests = 0;
bool filters_ok = true;
int scenario = 0;
std::vector<std::uint64_t> scenario_results;
std::vector<lobbyscreening::StringFilter> last_strings;
std::vector<lobbyscreening::NumericalFilter> last_numbers;

const char* scenario_value(std::uint64_t id, const char* key) {
    if (std::strcmp(key, "Game:mode") == 0) return "coop";
    if (std::strcmp(key, "Game:state") == 0) return "lobby";
    if (std::strcmp(key, "Game:difficulty") == 0) return "normal";
    if (std::strcmp(key, "Game:campaign") == 0) return "L4D2C1";
    if (id < 1001 || id > 1004) return "";
    static const char* tags[] = {"alpha", "beta", "beta", "zeta"};
    static const char* populations[] = {"1", "2", "3", "4"};
    if (std::strcmp(key, "case_tag") == 0) return tags[id - 1001];
    if (std::strcmp(key, "case_count") == 0) return populations[id - 1001];
    return "";
}

bool compare(int actual, int expected, int comparison) {
    switch (comparison) {
    case -2: return actual <= expected;
    case -1: return actual < expected;
    case 0: return actual == expected;
    case 1: return actual > expected;
    case 2: return actual >= expected;
    case 3: return actual != expected;
    default: return false;
    }
}
}

extern "C" {
__declspec(dllexport) void* __cdecl SteamAPI_SteamMatchmaking_v009() { return &player_count; }
__declspec(dllexport) void* __cdecl SteamAPI_SteamUser_v021() { return &player_count; }
__declspec(dllexport) void* __cdecl SteamAPI_SteamUtils_v010() { return &player_count; }
__declspec(dllexport) void* __cdecl SteamAPI_SteamUGC_v016() { return &player_count; }
__declspec(dllexport) std::uint32_t __cdecl SteamAPI_ISteamUGC_GetItemState(void*, std::uint64_t id) { return id == 123 ? 5 : 0; }
__declspec(dllexport) bool __cdecl SteamAPI_ISteamUser_BLoggedOn(void*) { return true; }
__declspec(dllexport) std::uint32_t __cdecl SteamAPI_ISteamUtils_GetAppID(void*) { return 550; }
__declspec(dllexport) void __cdecl SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter(void*, int value) { distance = value; }
__declspec(dllexport) void __cdecl SteamAPI_ISteamMatchmaking_AddRequestLobbyListResultCountFilter(void*, int value) { result_limit = value; }
__declspec(dllexport) void __cdecl SteamAPI_ISteamMatchmaking_AddRequestLobbyListFilterSlotsAvailable(void*, int value) { slots = value; }
__declspec(dllexport) void __cdecl SteamAPI_ISteamMatchmaking_AddRequestLobbyListNumericalFilter(void*, const char* key, int value, int comparison) {
    numerical_filters.push_back({true, key, value, comparison});
}
__declspec(dllexport) void __cdecl SteamAPI_ISteamMatchmaking_AddRequestLobbyListNearValueFilter(void*, const char* key, int value) { near_key = key; near_value = value; }
__declspec(dllexport) void __cdecl SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter(void*, const char* key, const char* value, int comparison) {
    if (std::strcmp(key, "Game:state") == 0) state_filter = value;
    if (scenario || std::strncmp(key, "custom_", 7) == 0 || std::strncmp(key, "disabled_", 9) == 0) string_filters.push_back({true, key, value, comparison});
}
__declspec(dllexport) std::uint64_t __cdecl SteamAPI_ISteamMatchmaking_RequestLobbyList(void*) {
    active_call = next_call++;
    ++total_requests;
    last_strings = string_filters;
    last_numbers = numerical_filters;
    if (scenario == 2) {
        scenario_results.clear();
        for (std::uint64_t id = 1; id <= 50 && scenario_results.size() < static_cast<std::size_t>(result_limit); ++id)
            scenario_results.push_back(id);
        count = static_cast<std::uint32_t>(scenario_results.size());
    } else if (scenario) {
        scenario_results.clear();
        for (std::uint64_t id = 1001; id <= 1004; ++id) {
            bool matches = true;
            for (const auto& filter : string_filters)
                matches = matches && compare(std::strcmp(scenario_value(id, filter.key.c_str()), filter.value.c_str()), 0, filter.comparison);
            for (const auto& filter : numerical_filters)
                matches = matches && compare(std::atoi(scenario_value(id, filter.key.c_str())), filter.value, filter.comparison);
            if (matches && scenario_results.size() < static_cast<std::size_t>(result_limit)) scenario_results.push_back(id);
        }
        count = static_cast<std::uint32_t>(scenario_results.size());
    } else if (!string_filters.empty()) {
        ++checked_requests;
        filters_ok = filters_ok && distance == 3 && result_limit == 37 && slots == 2 && string_filters.size() == 2 && numerical_filters.size() == 2 && near_key == "near_number" && near_value == 42;
        if (string_filters.size() == 2) filters_ok = filters_ok && string_filters[0].key == "custom_string" && string_filters[0].value == "value" && string_filters[0].comparison == 3 &&
            string_filters[1].key == "custom_second" && string_filters[1].value == "other" && string_filters[1].comparison == 0;
        if (numerical_filters.size() == 2) filters_ok = filters_ok && numerical_filters[0].key == "custom_number" && numerical_filters[0].value == 8 && numerical_filters[0].comparison == -2 &&
            numerical_filters[1].key == "custom_second_number" && numerical_filters[1].value == 3 && numerical_filters[1].comparison == 1;
    }
    if (!scenario) count = static_cast<std::uint32_t>((std::min)(result_limit, state_filter.empty() ? 50 : 40));
    player_count = state_filter.empty() ? 0 : 25;
    state_filter.clear();
    distance = result_limit = slots = -1;
    string_filters.clear(); numerical_filters.clear(); near_key.clear(); near_value = 0;
    return active_call;
}
__declspec(dllexport) int __cdecl FakeSteamCheckedRequests() { return checked_requests; }
__declspec(dllexport) bool __cdecl FakeSteamFiltersOk() { return filters_ok; }
__declspec(dllexport) int __cdecl FakeSteamRequests() { return total_requests; }
__declspec(dllexport) void __cdecl FakeSteamSetScenario(int value) { scenario = value; }
__declspec(dllexport) bool __cdecl FakeSteamHasString(const char* key, const char* value, int comparison) {
    for (const auto& filter : last_strings)
        if (filter.key == key && filter.value == value && filter.comparison == comparison) return true;
    return false;
}
__declspec(dllexport) bool __cdecl FakeSteamHasNumber(const char* key, int value, int comparison) {
    for (const auto& filter : last_numbers)
        if (filter.key == key && filter.value == value && filter.comparison == comparison) return true;
    return false;
}
__declspec(dllexport) void __cdecl SteamAPI_RegisterCallResult(SteamCallResult* target, std::uint64_t) { callback = target; }
__declspec(dllexport) void __cdecl SteamAPI_UnregisterCallResult(SteamCallResult*, std::uint64_t) { callback = nullptr; }
__declspec(dllexport) std::uint64_t __cdecl SteamAPI_ISteamMatchmaking_GetLobbyByIndex(void*, int index) {
    return scenario ? scenario_results.at(static_cast<std::size_t>(index)) : static_cast<std::uint64_t>(index + player_count + 1);
}
__declspec(dllexport) int __cdecl SteamAPI_ISteamMatchmaking_GetLobbyDataCount(void*, std::uint64_t id) { return scenario == 2 ? (id == 1 ? 80 : 2) : scenario ? 6 : id == 1 ? 4 : 2; }
__declspec(dllexport) bool __cdecl SteamAPI_ISteamMatchmaking_GetLobbyDataByIndex(void*, std::uint64_t id, int index, char* key, int key_size, char* value, int value_size) {
    if (scenario == 2 && id == 1 && index >= 4) {
        sprintf_s(key, key_size, "extra_field_%d", index);
        sprintf_s(value, value_size, "example_value_%d", index);
        return true;
    }
    if (scenario == 1) {
        const char* keys[] = {"Game:mode", "Game:state", "Game:difficulty", "Game:campaign", "case_tag", "case_count"};
        strncpy_s(key, key_size, keys[index], _TRUNCATE);
        strncpy_s(value, value_size, scenario_value(id, keys[index]), _TRUNCATE);
        return true;
    }
    const char* keys[] = {"Game:campaign", "Game:state", "Game:MissionInfo:addon", "Game:MissionInfo:workshopid"};
    const char* values[] = {id == 1 ? "Custom" : "L4D2C1", "game", "1", "123"};
    strncpy_s(key, key_size, keys[index], _TRUNCATE);
    strncpy_s(value, value_size, values[index], _TRUNCATE);
    return true;
}
__declspec(dllexport) int __cdecl SteamAPI_ISteamMatchmaking_GetNumLobbyMembers(void*, std::uint64_t) { return 0; }
__declspec(dllexport) int __cdecl SteamAPI_ISteamMatchmaking_GetLobbyMemberLimit(void*, std::uint64_t) { return 4; }
__declspec(dllexport) bool __cdecl SteamAPI_ISteamMatchmaking_GetLobbyGameServer(void*, std::uint64_t, std::uint32_t*, std::uint16_t*, std::uint64_t*) { return false; }
__declspec(dllexport) void __cdecl FakeSteamPump() {
    if (callback) {
        SteamCallResult* target = callback;
        callback = nullptr;
        target->Run(&count, false, active_call);
    }
}
__declspec(dllexport) void __cdecl FakeSteamFail() {
    if (callback) {
        SteamCallResult* target = callback;
        callback = nullptr;
        target->Run(nullptr, true, active_call);
    }
}
}
