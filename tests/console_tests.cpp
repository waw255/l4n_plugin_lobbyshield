#include "game_ui.h"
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
    assert(set_mode && registrations && layout_valid && invoke);
    using namespace lobbyscreening;
    if (std::wcscmp(argv[2], L"conflict") == 0) {
        set_mode(7);
        assert(register_lobby_command(on_command) == CommandRegistration::NameConflict);
        assert(registrations() == 0 && !invoke("open"));
    } else {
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
