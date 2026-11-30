#include "steam/room.h"
#include <cassert>
#include <cstring>
#include <string>
#include <windows.h>

using namespace lobbyscreening;

int wmain(int argc, wchar_t** argv) {
    assert(argc == 2);
    HMODULE steam = LoadLibraryW(argv[1]);
    assert(steam);
    auto pump = reinterpret_cast<void (__cdecl*)()>(GetProcAddress(steam, "FakeSteamPump"));
    auto data = reinterpret_cast<const char* (__cdecl*)(const char*)>(GetProcAddress(steam, "FakeSteamLobbyData"));
    auto joined = reinterpret_cast<bool (__cdecl*)()>(GetProcAddress(steam, "FakeSteamRoomJoined"));
    auto fail = reinterpret_cast<void (__cdecl*)(bool)>(GetProcAddress(steam, "FakeSteamRoomFail"));
    auto kick = reinterpret_cast<void (__cdecl*)()>(GetProcAddress(steam, "FakeSteamRoomKick"));
    assert(pump && data && joined && fail && kick);
    RoomController controller;
    assert(!controller.host_permission());
    HostProfile profile;
    profile.host_campaign = "L4D2C2";
    std::string error;
    assert(controller.create(profile, error) && controller.creating());
    pump();
    controller.tick();
    assert(controller.lobby() == 109775241300000123ULL && joined());
    assert(controller.host_permission()==std::optional<bool>(true));
    assert(controller.last_entered_lobby() == controller.lobby() && controller.last_entered_result() == 1);
    assert(std::strcmp(data("Game:campaign"), "L4D2C2") == 0);
    assert(std::strcmp(data("LobbyScreening:version"), "1.1") == 0);
    assert(controller.members().size() == 1 && controller.members()[0].name == "Fake Player");
    const auto native_id = controller.lobby();
    controller.forget();
    assert(!controller.lobby() && joined());
    assert(controller.adopt(native_id, profile, error));
    assert(controller.lobby() == native_id && joined());
    assert(controller.send("你好", error));
    controller.tick();
    assert(controller.messages().size() == 1 && controller.messages().front().text == "你好");
    auto other_owner = reinterpret_cast<void (__cdecl*)(bool)>(GetProcAddress(steam, "FakeSteamOtherOwner"));
    auto writes = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(steam, "FakeSteamRoomWrites"));
    assert(other_owner && writes);
    other_owner(true);
    controller.forget();
    const auto before_writes = writes();
    assert(!controller.adopt(native_id, profile, error));
    assert(controller.observe(native_id, error) && !controller.local_owner());
    assert(controller.host_permission()==std::optional<bool>(false));
    assert(controller.value("Game:campaign") == "L4D2C2" && controller.value("missing").empty());
    assert(writes() == before_writes); // Guest view cannot mutate the host's lobby settings.
    assert(controller.send("成员聊天", error));
    controller.tick();
    assert(controller.messages().size() == 1 && controller.messages().front().text == "成员聊天");
    other_owner(false);
    controller.leave();
    assert(!controller.lobby() && !joined());
    assert(!controller.send("test", error));
    assert(controller.create(profile, error));
    pump();
    controller.tick();
    assert(controller.lobby() && joined());
    kick();
    controller.tick();
    assert(!controller.lobby() && !joined() && controller.members().empty());
    assert(controller.create(profile, error));
    pump(); controller.tick();
    const auto lost_lobby=controller.lobby();
    auto native_leave=reinterpret_cast<void(__cdecl*)(void*,std::uint64_t)>(GetProcAddress(steam,"SteamAPI_ISteamMatchmaking_LeaveLobby"));
    assert(native_leave && lost_lobby);
    native_leave(nullptr,lost_lobby);
    assert(controller.lobby()==lost_lobby && !controller.host_permission()); // Invalid owner is unknown, not a member role.
    // A data update with no explicit local Leave event must still notice that
    // Steam's member list no longer contains us.
    struct DataUpdate { std::uint64_t lobby,member; std::uint8_t success; } update{lost_lobby,lost_lobby,1};
    controller.receive(505,&update,false,0); controller.tick();
    assert(!controller.lobby() && controller.members().empty());
    assert(controller.create(profile, error));
    controller.leave();
    pump();
    controller.tick();
    assert(!controller.lobby() && !joined());
    fail(true);
    assert(controller.create(profile, error));
    pump();
    controller.tick();
    assert(!controller.creating() && !controller.lobby());
    assert(controller.query_lobby(109775241300000123ULL,error) && controller.query_result()==1);
    pump(); controller.tick(); assert(controller.query_result()==2 && !controller.lobby() && !joined());
    assert(controller.query_lobby(109775241300000124ULL,error)); pump(); controller.tick();
    assert(controller.query_result()==-1 && !controller.lobby() && !joined());
}
