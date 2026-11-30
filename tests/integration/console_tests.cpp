#include "game/game_ui.h"
#include <cassert>
#include <cstring>
#include <vector>
#include <windows.h>

namespace {
std::vector<lobbyscreening::ConsoleAction> actions;
void on_command(lobbyscreening::ConsoleAction action) { actions.push_back(action); }
}

int wmain(int argc, wchar_t** argv) {
    assert(argc == 3);
    HMODULE library = LoadLibraryW(argv[1]);
    assert(library);
    auto set_mode = reinterpret_cast<void (__cdecl*)(int)>(GetProcAddress(library, "FakeSetMode"));
    auto registrations = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(library, "FakeRegisteredCount"));
    auto layout_valid = reinterpret_cast<bool (__cdecl*)()>(GetProcAddress(library, "FakeRegisteredLayoutValid"));
    auto invoke = reinterpret_cast<bool (__cdecl*)(const char*)>(GetProcAddress(library, "FakeInvokeLobby"));
    auto disconnects = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(library, "FakeDisconnectDispatches"));
    auto valid_arguments = reinterpret_cast<bool (__cdecl*)()>(GetProcAddress(library, "FakeArgumentsValid"));
    assert(set_mode && registrations && layout_valid && invoke);
    using namespace lobbyscreening;
    if (std::wcscmp(argv[2], L"conflict") == 0) {
        set_mode(7);
        assert(register_lobby_command(on_command) == CommandRegistration::NameConflict);
        assert(registrations() == 0 && !invoke("open"));
    } else {
        assert(disconnects && valid_arguments);
        for (int mode = 1; mode <= 6; ++mode) {
            set_mode(mode);
            assert(!disconnect_game());
        }
        set_mode(0);
        assert(disconnect_game() && disconnects() == 1 && valid_arguments());
        auto override_value=reinterpret_cast<const char*(__cdecl*)()>(GetProcAddress(library,"FakeServerOverride"));
        auto change_override=reinterpret_cast<void(__cdecl*)(const char*)>(GetProcAddress(library,"FakeChangeOverride"));
        assert(override_value && change_override);
        assert(override_dedicated_server("127.0.0.1:27015") && !std::strcmp(override_value(),"127.0.0.1:27015"));
        assert(override_dedicated_server("127.0.0.2:27015") && restore_dedicated_server() && !std::strcmp(override_value(),"before-plugin"));
        assert(override_dedicated_server("127.0.0.3:27015")); change_override("user-edited");
        assert(restore_dedicated_server() && !std::strcmp(override_value(),"user-edited"));
        assert(!override_dedicated_server("127.0.0.1:27015;quit"));
        set_mode(1);
        assert(register_lobby_command(on_command) == CommandRegistration::Unavailable);
        set_mode(5);
        assert(register_lobby_command(on_command) == CommandRegistration::Unavailable);
        set_mode(0);
        assert(register_lobby_command(on_command) == CommandRegistration::Registered);
        assert(register_lobby_command(on_command) == CommandRegistration::Registered && registrations() == 1 && layout_valid());
        assert(invoke(nullptr) && invoke("open") && invoke("close") && invoke("toggle") && invoke("unknown"));
        assert(actions.size() == 4);
        assert(actions[0] == ConsoleAction::Open && actions[1] == ConsoleAction::Open);
        assert(actions[2] == ConsoleAction::Close && actions[3] == ConsoleAction::Toggle);
    }
    FreeLibrary(library);
    return 0;
}
