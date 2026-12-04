#include "steam/steam.h"
#include "../fixtures/l4d2_packets.h"
#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace {
using lobbyscreening::SteamCallResult;
struct PendingResult { SteamCallResult* target; bool create; std::uint32_t count; };
std::map<std::uint64_t, PendingResult> pending_results;
std::map<std::uint64_t, bool> create_calls;
std::map<std::uint64_t, std::uint64_t> join_calls;
std::map<std::uint64_t,int> call_failures;
int callback_type(const void* target) {
    int type=0;
    std::memcpy(&type,static_cast<const char*>(target)+8,sizeof(type));
    return type;
}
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
int last_distance = -1, last_result_limit = -1, last_slots = -1, last_near_value = 0;
std::string last_near_key;
// Real Steam permits multiple listeners for one callback ID. Lab and native
// observers must both receive a broadcast, regardless of registration order.
std::map<int, std::vector<SteamCallResult*>> room_callbacks;
void broadcast(int callback, void* data) {
    const auto listeners = room_callbacks[callback];
    for (auto* target : listeners) target->Run(data);
}
bool room_joined = false;
bool room_fail = false;
bool room_other_owner = false;
int room_writes = 0;
std::map<std::string, std::string> room_data;
std::string room_chat;
std::uint64_t queried_lobby=0;
int query_success = -1;
constexpr std::uint64_t room_id = 109775241300000123ULL;
std::uint64_t lab_joined = 0;
unsigned int join_response = 1;
int join_count = 0, leave_count = 0;
bool join_accepted = true;
int lab_member_count = 1;
bool server_available = false;
std::uint32_t server_ip = 0;
std::uint16_t server_port = 0;
std::uint64_t server_id = 0;
struct LabChat { std::uint64_t lobby = 0, sender = 0; std::vector<std::uint8_t> bytes; };
std::map<unsigned int,LabChat> lab_chat_entries;
unsigned int lab_chat_index = 100;
std::vector<std::uint8_t> lab_sent;
int lab_sends = 0;
int lab_read_counts[5]{};
int lab_auto_reply = 0;
int lab_owner_delayed_reads = 0, lab_drop_replies = 0, lab_reject_sends = 0;
bool lab_direct_allowed = false;
bool lab_strict_chat_scope = false, lab_chat_in_callback = false;
int lab_expired_chat_reads = 0;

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
__declspec(dllexport) void* __cdecl SteamAPI_SteamFriends_v017() { return &player_count; }
__declspec(dllexport) const char* __cdecl SteamAPI_ISteamFriends_GetFriendPersonaName(void*, std::uint64_t) { return "Fake Player"; }
__declspec(dllexport) std::uint32_t __cdecl SteamAPI_ISteamUGC_GetItemState(void*, std::uint64_t id) { return id == 123 ? 5 : 0; }
__declspec(dllexport) bool __cdecl SteamAPI_ISteamUser_BLoggedOn(void*) { return true; }
__declspec(dllexport) std::uint64_t __cdecl SteamAPI_ISteamUser_GetSteamID(void*) { return 76561198000000000ULL; }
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
    last_distance = distance; last_result_limit = result_limit; last_slots = slots;
    last_near_key = near_key; last_near_value = near_value;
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
            if (matches) scenario_results.push_back(id);
        }
        if(!near_key.empty()) std::stable_sort(scenario_results.begin(),scenario_results.end(),[](std::uint64_t a,std::uint64_t b) {
            return std::abs(std::atoi(scenario_value(a,near_key.c_str()))-near_value)<std::abs(std::atoi(scenario_value(b,near_key.c_str()))-near_value);
        });
        if(scenario_results.size()>static_cast<std::size_t>(result_limit)) scenario_results.resize(result_limit);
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
__declspec(dllexport) int __cdecl FakeSteamLastDistance() { return last_distance; }
__declspec(dllexport) int __cdecl FakeSteamLastResultLimit() { return last_result_limit; }
__declspec(dllexport) int __cdecl FakeSteamLastSlots() { return last_slots; }
__declspec(dllexport) bool __cdecl FakeSteamLastNear(const char* key, int value) { return last_near_key == key && last_near_value == value; }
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
__declspec(dllexport) void __cdecl SteamAPI_RegisterCallResult(SteamCallResult* target, std::uint64_t call) {
    pending_results[call] = {target, create_calls.count(call) != 0, count};
}
__declspec(dllexport) void __cdecl SteamAPI_UnregisterCallResult(SteamCallResult* target, std::uint64_t call) {
    const auto found = pending_results.find(call);
    if (found != pending_results.end() && found->second.target == target) pending_results.erase(found);
    create_calls.erase(call);
    join_calls.erase(call);
}
__declspec(dllexport) void __cdecl SteamAPI_RegisterCallback(SteamCallResult* target, int callback_id) {
    // The SDK writes through CCallbackBase's binary layout, not the adapter's
    // own C++ member names. This catches padding/alignment regressions.
    static_cast<unsigned char*>(static_cast<void*>(target))[4]|=1;
    std::memcpy(static_cast<char*>(static_cast<void*>(target))+8,&callback_id,sizeof(callback_id));
    auto& listeners = room_callbacks[callback_id];
    if (std::find(listeners.begin(), listeners.end(), target) == listeners.end()) listeners.push_back(target);
}
__declspec(dllexport) void __cdecl SteamAPI_UnregisterCallback(SteamCallResult* target) {
    static_cast<unsigned char*>(static_cast<void*>(target))[4]&=static_cast<unsigned char>(~1u);
    for (auto& entry : room_callbacks) {
        auto& listeners = entry.second;
        listeners.erase(std::remove(listeners.begin(), listeners.end(), target), listeners.end());
    }
}
__declspec(dllexport) std::uint64_t __cdecl SteamAPI_ISteamMatchmaking_JoinLobby(void*, std::uint64_t id) {
    ++join_count;
    if (!join_accepted || !id) return 0;
    const auto call = next_call++; join_calls[call] = id; return call;
}
__declspec(dllexport) void __cdecl FakeSteamJoinResponse(unsigned int value) { join_response = value; }
__declspec(dllexport) void __cdecl FakeSteamJoinAccepted(bool value) { join_accepted = value; }
__declspec(dllexport) int __cdecl FakeSteamJoinCalls() { return join_count; }
__declspec(dllexport) int __cdecl FakeSteamLeaveCalls() { return leave_count; }
__declspec(dllexport) std::uint64_t __cdecl FakeSteamLabJoinedLobby() { return lab_joined; }
__declspec(dllexport) int __cdecl SteamAPI_ISteamUtils_GetAPICallFailureReason(void*,std::uint64_t call) {
    const auto found=call_failures.find(call); return found==call_failures.end()?-1:found->second;
}
__declspec(dllexport) void __cdecl FakeSteamLabMemberCount(int count_value) { lab_member_count = count_value; }
__declspec(dllexport) void __cdecl FakeSteamMembersChanged(std::uint64_t lobby, std::uint64_t user, unsigned int change) {
    struct Update { std::uint64_t lobby, user, actor; std::uint32_t change; } event{lobby, user, user, change};
    broadcast(506, &event);
}
__declspec(dllexport) void __cdecl FakeSteamEmitEnter(std::uint64_t lobby, unsigned int response) {
    struct Enter { std::uint64_t lobby; std::uint32_t permissions; bool locked; std::uint32_t response; } event{lobby, 0, false, response};
    broadcast(504, &event);
}
__declspec(dllexport) void __cdecl FakeSteamServerData(bool available, std::uint32_t ip, std::uint16_t port, std::uint64_t id) {
    server_available = available; server_ip = ip; server_port = port; server_id = id;
}
__declspec(dllexport) void __cdecl FakeSteamGameCreated(std::uint64_t lobby, std::uint64_t server, std::uint32_t ip, std::uint16_t port) {
    struct Created { std::uint64_t lobby, server; std::uint32_t ip; std::uint16_t port; } event{lobby, server, ip, port};
    broadcast(509, &event);
}
__declspec(dllexport) std::uint64_t __cdecl SteamAPI_ISteamMatchmaking_CreateLobby(void*, int type, int maximum) {
    if (type != 2 || maximum < 1 || maximum > 250) return 0;
    active_call = next_call++;
    create_calls[active_call] = true;
    return active_call;
}
__declspec(dllexport) void __cdecl SteamAPI_ISteamMatchmaking_LeaveLobby(void*, std::uint64_t id) {
    ++leave_count; if (id == room_id) room_joined = false;
    if (id == lab_joined) lab_joined = 0;
}
__declspec(dllexport) bool __cdecl SteamAPI_ISteamMatchmaking_SetLobbyData(void*, std::uint64_t id, const char* key, const char* value) {
    if (!room_joined || id != room_id) return false;
    ++room_writes;
    room_data[key] = value;
    return true;
}
__declspec(dllexport) void __cdecl FakeSteamOtherOwner(bool value) { room_other_owner = value; }
__declspec(dllexport) void __cdecl FakeSteamNativeRoom(bool joined,bool owner) { room_joined=joined; room_other_owner=!owner; }
__declspec(dllexport) int __cdecl FakeSteamRoomWrites() { return room_writes; }
__declspec(dllexport) const char* __cdecl SteamAPI_ISteamMatchmaking_GetLobbyData(void*, std::uint64_t id, const char* key) {
    const auto found = room_data.find(key);
    return room_joined && id == room_id && found != room_data.end() ? found->second.c_str() : "";
}
__declspec(dllexport) const char* __cdecl FakeSteamLobbyData(const char* key) { return room_data[key].c_str(); }
__declspec(dllexport) void __cdecl FakeSteamObservedData(const char* key,const char* value) { room_data[key]=value; }
__declspec(dllexport) bool __cdecl FakeSteamRoomJoined() { return room_joined; }
__declspec(dllexport) void __cdecl FakeSteamRoomFail(bool fail_room) { room_fail = fail_room; }
__declspec(dllexport) void __cdecl FakeSteamRoomKick() {
    struct ChatUpdate { std::uint64_t lobby; std::uint64_t user; std::uint64_t actor; std::uint32_t change; } event{
        room_id, 76561198000000000ULL, 76561198000000001ULL, 8};
    room_joined = false;
    if (lab_joined == room_id) lab_joined = 0;
    broadcast(506, &event);
}
__declspec(dllexport) std::uint64_t __cdecl SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex(void*, std::uint64_t id, int index) {
    if (id && lab_joined == id && index >= 0 && index < lab_member_count) return 76561198000000000ULL + index;
    return room_joined && id == room_id && index == 0 ? 76561198000000000ULL : 0;
}
__declspec(dllexport) std::uint64_t __cdecl SteamAPI_ISteamMatchmaking_GetLobbyOwner(void*, std::uint64_t id) {
    if(id && lab_joined==id && lab_owner_delayed_reads>0){--lab_owner_delayed_reads;return 0;}
    return ((room_joined && id == room_id) || lab_joined == id || (id && lab_direct_allowed)) ? (room_other_owner ? 76561198000000001ULL : 76561198000000000ULL) : 0;
}
__declspec(dllexport) bool __cdecl SteamAPI_ISteamMatchmaking_SetLobbyType(void*, std::uint64_t id, int type) {
    return room_joined && id == room_id && type == 2;
}
__declspec(dllexport) bool __cdecl SteamAPI_ISteamMatchmaking_SetLobbyMemberLimit(void*, std::uint64_t id, int limit) {
    return room_joined && id == room_id && limit >= 1 && limit <= 250;
}
__declspec(dllexport) void __cdecl FakeSteamLabChat(std::uint64_t lobby,std::uint64_t sender,const void* data,int length);
__declspec(dllexport) bool __cdecl SteamAPI_ISteamMatchmaking_SendLobbyChatMsg(void*, std::uint64_t id, const void* data, int length) {
    ++lab_read_counts[4];
    if (id && (id == lab_joined || lab_direct_allowed) && data && length > 0 && length <= 4096) {
        if(lab_reject_sends>0){--lab_reject_sends;return false;}
        const auto* bytes=static_cast<const std::uint8_t*>(data); lab_sent.assign(bytes,bytes+length); ++lab_sends;
        if(lab_drop_replies>0)--lab_drop_replies;
        else if(lab_auto_reply) {
            const auto reply=lab_auto_reply==2?lab_fixtures::rejected():lab_auto_reply==3?lab_fixtures::reply_with_members():lab_fixtures::reply();
            FakeSteamLabChat(id,76561198000000001ULL,reply.data(),static_cast<int>(reply.size()));
        }
        return true;
    }
    if (!room_joined || id != room_id || length <= 0 || length > 4096) return false;
    room_chat.assign(static_cast<const char*>(data), static_cast<std::size_t>(length - 1));
    struct Chat { std::uint64_t lobby; std::uint64_t user; std::uint8_t type; std::uint32_t index; } event{room_id, 76561198000000000ULL, 1, 7};
    broadcast(507, &event);
    return true;
}
__declspec(dllexport) int __cdecl SteamAPI_ISteamMatchmaking_GetLobbyChatEntry(void*, std::uint64_t id, int index, std::uint64_t* user, void* data, int length, int* type) {
    const auto lab=lab_chat_entries.find(static_cast<unsigned int>(index));
    if(lab!=lab_chat_entries.end() && lab->second.lobby==id && length>=static_cast<int>(lab->second.bytes.size())) {
        if(lab_strict_chat_scope && !lab_chat_in_callback) { ++lab_expired_chat_reads; return 0; }
        *user=lab->second.sender; *type=1; std::memcpy(data,lab->second.bytes.data(),lab->second.bytes.size());
        return static_cast<int>(lab->second.bytes.size());
    }
    if (!room_joined || id != room_id || index != 7 || length < static_cast<int>(room_chat.size() + 1)) return 0;
    *user = 76561198000000000ULL;
    *type = 1;
    std::memcpy(data, room_chat.c_str(), room_chat.size() + 1);
    return static_cast<int>(room_chat.size() + 1);
}
__declspec(dllexport) void __cdecl FakeSteamLabChat(std::uint64_t lobby,std::uint64_t sender,const void* data,int length) {
    if(!data || length<=0 || length>4096) return;
    if(lab_chat_entries.size()>=256) lab_chat_entries.erase(lab_chat_entries.begin());
    const auto* bytes=static_cast<const std::uint8_t*>(data);
    const auto index=++lab_chat_index;
    lab_chat_entries[index]={lobby,sender,{bytes,bytes+length}};
    struct Chat { std::uint64_t lobby,user; std::uint8_t type; std::uint32_t index; } event{lobby,sender,1,index};
    lab_chat_in_callback=true; broadcast(507,&event); lab_chat_in_callback=false;
}
__declspec(dllexport) int __cdecl FakeSteamLabSends() { return lab_sends; }
__declspec(dllexport) void __cdecl FakeSteamLabStrictChatScope(bool strict) { lab_strict_chat_scope=strict; }
__declspec(dllexport) int __cdecl FakeSteamLabExpiredReads() { return lab_expired_chat_reads; }
__declspec(dllexport) void __cdecl FakeSteamLabDirectAllowed(bool allowed) { lab_direct_allowed=allowed; }
__declspec(dllexport) void __cdecl FakeSteamLabAutoReply(int value) { lab_auto_reply=value; }
__declspec(dllexport) void __cdecl FakeSteamLabOwnerDelayed(int reads) { lab_owner_delayed_reads=reads; }
__declspec(dllexport) void __cdecl FakeSteamLabDropReplies(int count_value) { lab_drop_replies=count_value; }
__declspec(dllexport) void __cdecl FakeSteamLabRejectSends(int count_value) { lab_reject_sends=count_value; }
__declspec(dllexport) int __cdecl FakeSteamLabReadCount(int kind) { return kind>=0 && kind<5?lab_read_counts[kind]:-1; }
__declspec(dllexport) int __cdecl FakeSteamLabSent(void* output,int capacity) {
    if(capacity<static_cast<int>(lab_sent.size())) return 0;
    std::memcpy(output,lab_sent.data(),lab_sent.size()); return static_cast<int>(lab_sent.size());
}
__declspec(dllexport) std::uint64_t __cdecl SteamAPI_ISteamMatchmaking_GetLobbyByIndex(void*, int index) {
    return scenario ? scenario_results.at(static_cast<std::size_t>(index)) : static_cast<std::uint64_t>(index + player_count + 1);
}
__declspec(dllexport) int __cdecl SteamAPI_ISteamMatchmaking_GetLobbyDataCount(void*, std::uint64_t id) {
    ++lab_read_counts[1];
    if (id == room_id && !room_data.empty()) return static_cast<int>(room_data.size());
    return scenario == 2 ? (id == 1 ? 80 : 2) : scenario ? 6 : id == 1 ? 4 : 2;
}
__declspec(dllexport) bool __cdecl SteamAPI_ISteamMatchmaking_GetLobbyDataByIndex(void*, std::uint64_t id, int index, char* key, int key_size, char* value, int value_size) {
    if (id == room_id && !room_data.empty()) {
        if (index < 0 || index >= static_cast<int>(room_data.size())) return false;
        auto entry = room_data.begin(); std::advance(entry, index);
        strncpy_s(key, key_size, entry->first.c_str(), _TRUNCATE); strncpy_s(value, value_size, entry->second.c_str(), _TRUNCATE); return true;
    }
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
__declspec(dllexport) int __cdecl SteamAPI_ISteamMatchmaking_GetNumLobbyMembers(void*, std::uint64_t id) {
    ++lab_read_counts[2];
    return id && lab_joined == id ? lab_member_count : room_joined && id == room_id ? 1 : 0;
}
__declspec(dllexport) int __cdecl SteamAPI_ISteamMatchmaking_GetLobbyMemberLimit(void*, std::uint64_t) { return 4; }
__declspec(dllexport) bool __cdecl SteamAPI_ISteamMatchmaking_GetLobbyGameServer(void*, std::uint64_t, std::uint32_t* ip, std::uint16_t* port, std::uint64_t* id) {
    ++lab_read_counts[3];
    *ip = server_ip; *port = server_port; *id = server_id; return server_available;
}
__declspec(dllexport) bool __cdecl SteamAPI_ISteamMatchmaking_RequestLobbyData(void*, std::uint64_t id) { ++lab_read_counts[0]; queried_lobby=id; return id!=0; }
__declspec(dllexport) void __cdecl FakeSteamDataResponse(int success) { query_success=success; }
__declspec(dllexport) void __cdecl FakeSteamPump() {
    if(queried_lobby && room_callbacks.count(505)) {
        struct Update { std::uint64_t lobby,member; std::uint8_t success; } update{queried_lobby,queried_lobby,static_cast<std::uint8_t>(query_success<0?queried_lobby==room_id:query_success!=0)};
        queried_lobby=0; broadcast(505, &update);
    }
    const auto completed = std::move(pending_results);
    pending_results.clear();
    for (const auto& entry : completed) {
        auto* target = entry.second.target;
        const auto joined = join_calls.find(entry.first);
        const int expected_type=joined!=join_calls.end()?504:entry.second.create?513:510;
        const int expected_size=joined!=join_calls.end()?24:entry.second.create?16:4;
        if(callback_type(target)!=expected_type || target->GetCallbackSizeBytes()!=expected_size) {
            call_failures[entry.first]=3;
            target->Run(nullptr,true,entry.first); join_calls.erase(entry.first); create_calls.erase(entry.first); continue;
        }
        if (joined != join_calls.end()) {
            const auto id = joined->second; join_calls.erase(joined);
            struct Enter { std::uint64_t lobby; std::uint32_t permissions; bool locked; std::uint32_t response; } result{id, 0, false, join_response};
            if (join_response == 1) { lab_joined = id; if (id == room_id) room_joined = true; }
            // Exercise the difficult order: the global callback arrives first.
            broadcast(504, &result); target->Run(&result, false, entry.first);
        } else if (entry.second.create) {
            struct Created { int result; std::uint64_t lobby; } result{room_fail ? 2 : 1, room_fail ? 0 : room_id};
            create_calls.erase(entry.first);
            room_joined = !room_fail;
            target->Run(&result, false, entry.first);
            if (room_joined && room_callbacks.count(504)) {
                struct Enter { std::uint64_t lobby; std::uint32_t permissions; bool locked; std::uint32_t response; } event{room_id, 0, false, 1};
                broadcast(504, &event);
            }
        } else {
            auto returned = entry.second.count;
            target->Run(&returned, false, entry.first);
        }
    }
}
__declspec(dllexport) void __cdecl FakeSteamFail() {
    if (!pending_results.empty()) {
        const auto first = *pending_results.begin();
        pending_results.erase(pending_results.begin());
        create_calls.erase(first.first);
        join_calls.erase(first.first);
        call_failures[first.first]=1;
        first.second.target->Run(nullptr, true, first.first);
    }
}
}
