#include "steam/steam.h"
#include "steam/room.h"
#include <cassert>
#include <iostream>
#include <windows.h>

using namespace lobbyscreening;

int wmain(int argc, wchar_t** argv) {
    assert(argc == 2);
    HMODULE library = LoadLibraryW(argv[1]);
    assert(library);
    auto pump = reinterpret_cast<void (__cdecl*)()>(GetProcAddress(library, "FakeSteamPump"));
    assert(pump);
    Controller search;
    RoomController room;
    std::string error;
    HostProfile profile;
    assert(search.start(false));
    search.tick();
    assert(search.waiting());
    assert(room.create(profile, error));
    pump();
    search.tick();
    room.tick();
    assert(!room.creating() && room.lobby() && !search.catalog().records().empty());
    search.stop();
    room.leave();
    // Discarding a stopped search must not consume the independent CreateLobby call result.
    assert(search.start(false));
    search.tick();
    assert(search.waiting());
    assert(room.create(profile, error));
    search.reset_for_config();
    pump();
    room.tick();
    search.tick();
    assert(room.lobby() && !search.running() && search.catalog().records().empty());
    room.leave();
    Controller matching;
    // A stopped channel still owns its outstanding Steam search until its
    // callback is drained. Matching must wait and keep a separate catalog.
    assert(search.start(false)); search.tick(); assert(search.waiting()); search.stop();
    assert(!matching.start(false)); matching.tick(); assert(!matching.waiting());
    pump(); search.tick(); assert(matching.start(false)); matching.tick(); assert(matching.waiting());
    const auto channel_size = search.catalog().records().size();
    const auto channel_revision = search.catalog().revision();
    pump(); matching.tick();
    assert(!matching.catalog().records().empty());
    assert(search.catalog().records().size() == channel_size && search.catalog().revision() == channel_revision);
    matching.stop();
    std::cout << "Independent Steam search and lobby creation callbacks passed\n";
}
