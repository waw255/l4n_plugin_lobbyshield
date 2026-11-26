#include <cstring>
#include <windows.h>

namespace {
int mode = 0;
int dispatches = 0;
bool arguments_valid = true;
DWORD dispatch_thread = 0;
void* registered_command = nullptr;
int registered_count = 0;
DWORD registration_thread = 0;

struct CommandArguments {
    int argc;
    int argv0_size;
    char command_text[512];
    char argv_text[512];
    const char* argv[64];
};

class FakeCommandBase {
public:
    explicit FakeCommandBase(const char* name) : name_(name) {}
    virtual void pad0() {}
    virtual bool is_command() { return false; }
    virtual void pad2() {}
    virtual void pad3() {}
    virtual void pad4() {}
    virtual void pad5() {}
    virtual const char* get_name() { return name_; }
    virtual void pad7() {}
    virtual void pad8() {}
    virtual void pad9() {}
    virtual void pad10() {}
    virtual void pad11() {}
private:
    const char* name_;
};

class FakeCommand : public FakeCommandBase {
public:
    FakeCommand() : FakeCommandBase("gameui_activate") {}
    bool is_command() override { return true; }
    virtual void pad12() {}
    virtual void pad13() {}
    virtual void dispatch(const CommandArguments& arguments) {
        ++dispatches;
        dispatch_thread = GetCurrentThreadId();
        arguments_valid = arguments_valid && arguments.argc == 1 && arguments.argv0_size == 15 &&
                          std::strcmp(arguments.command_text, "gameui_activate") == 0 &&
                          arguments.argv[0] && std::strcmp(arguments.argv[0], "gameui_activate") == 0 &&
                          arguments.argv[1] == nullptr;
    }
};

FakeCommandBase hostip("hostip");
FakeCommandBase wrong_name("wrong_name");
FakeCommandBase non_command("gameui_activate");
FakeCommand command;

class FakeCvar {
public:
    virtual void pad0() {}
    virtual void pad1() {}
    virtual void pad2() {}
    virtual void pad3() {}
    virtual void pad4() {}
    virtual void pad5() {}
    virtual void register_command(void* object) { registered_command = object; ++registered_count; registration_thread = GetCurrentThreadId(); }
    virtual void pad7() {}
    virtual void pad8() {}
    virtual void pad9() {}
    virtual FakeCommandBase* find_base(const char* name) {
        if (std::strcmp(name, "lobbyshield") == 0) {
            if (mode == 7) return &wrong_name;
            return reinterpret_cast<FakeCommandBase*>(registered_command);
        }
        if (std::strcmp(name, "hostip") != 0) return nullptr;
        return mode == 5 ? &wrong_name : &hostip;
    }
    virtual void pad11() {}
    virtual void pad12() {}
    virtual void pad13() {}
    virtual FakeCommandBase* find_command(const char* name) {
        if (mode == 6) RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
        if (std::strcmp(name, "gameui_activate") != 0 || mode == 2) return nullptr;
        if (mode == 3) return &wrong_name;
        if (mode == 4) return &non_command;
        return &command;
    }
};
FakeCvar cvar;
}

extern "C" __declspec(dllexport) void* __cdecl CreateInterface(const char* name, int*) {
    return mode != 1 && std::strcmp(name, "VEngineCvar007") == 0 ? &cvar : nullptr;
}

extern "C" __declspec(dllexport) void __cdecl FakeSetMode(int value) { mode = value; }
extern "C" __declspec(dllexport) int __cdecl FakeDispatches() { return dispatches; }
extern "C" __declspec(dllexport) bool __cdecl FakeArgumentsValid() { return arguments_valid; }
extern "C" __declspec(dllexport) DWORD __cdecl FakeDispatchThread() { return dispatch_thread; }
extern "C" __declspec(dllexport) int __cdecl FakeRegisteredCount() { return registered_count; }
extern "C" __declspec(dllexport) DWORD __cdecl FakeRegistrationThread() { return registration_thread; }
extern "C" __declspec(dllexport) bool __cdecl FakeRegisteredLayoutValid() {
    if (!registered_command) return false;
    auto table = *reinterpret_cast<void***>(registered_command);
    using Check = bool (__thiscall*)(void*);
    using GetText = const char* (__thiscall*)(void*);
    using GetInt = int (__thiscall*)(void*);
    auto name = reinterpret_cast<GetText>(table[6])(registered_command);
    auto help = reinterpret_cast<GetText>(table[7])(registered_command);
    const auto stored_name = *reinterpret_cast<const char**>(static_cast<char*>(registered_command) + 0x0c);
    return reinterpret_cast<Check>(table[1])(registered_command) && reinterpret_cast<Check>(table[8])(registered_command) &&
           name && name == stored_name && std::strcmp(name, "lobbyshield") == 0 && help &&
           reinterpret_cast<GetInt>(table[5])(registered_command) == 0 && reinterpret_cast<GetInt>(table[9])(registered_command) == -1;
}
extern "C" __declspec(dllexport) bool __cdecl FakeInvokeLobby(const char* argument) {
    if (!registered_command) return false;
    auto table = *reinterpret_cast<void***>(registered_command);
    CommandArguments arguments{};
    arguments.argc = argument ? 2 : 1;
    arguments.argv[0] = "lobbyshield";
    arguments.argv[1] = argument;
    using Dispatch = void (__thiscall*)(void*, const CommandArguments&);
    reinterpret_cast<Dispatch>(table[14])(registered_command, arguments);
    return true;
}
