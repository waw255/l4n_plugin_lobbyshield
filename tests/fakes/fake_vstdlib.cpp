#include <cstring>
#include <cstddef>
#include <windows.h>

namespace {
int mode = 0;
int dispatches = 0;
int disconnect_dispatches = 0;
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
    explicit FakeCommand(const char* name) : FakeCommandBase(name) {}
    bool is_command() override { return true; }
    virtual void pad12() {}
    virtual void pad13() {}
    virtual void dispatch(const CommandArguments& arguments) {
        const auto name = get_name();
        if (std::strcmp(name, "disconnect") == 0) ++disconnect_dispatches;
        else ++dispatches;
        dispatch_thread = GetCurrentThreadId();
        arguments_valid = arguments_valid && arguments.argc == 1 && arguments.argv0_size == static_cast<int>(std::strlen(name)) &&
                          std::strcmp(arguments.command_text, name) == 0 && std::strcmp(arguments.argv_text, name) == 0 &&
                          arguments.argv[0] && std::strcmp(arguments.argv[0], name) == 0 &&
                          arguments.argv[1] == nullptr;
    }
};

FakeCommandBase hostip("hostip");
FakeCommandBase wrong_name("wrong_name");
FakeCommandBase non_command("gameui_activate");
FakeCommand command("gameui_activate");
FakeCommand disconnect_command("disconnect");

struct FakeVariable {
    void** table=nullptr;
    unsigned char padding[0x14]{};
    void** setter_table=nullptr;
    FakeVariable* parent=nullptr;
    const char* default_value="";
    const char* text=nullptr;
    char value[4096]="before-plugin";
};
FakeVariable server_variable;
bool __fastcall variable_command(void*,void*) { return false; }
const char* __fastcall variable_name(void*,void*) { return "mm_dedicated_force_servers"; }
void __fastcall variable_set(void* self,void*,const char* value) {
    auto* var=reinterpret_cast<FakeVariable*>(static_cast<char*>(self)-0x18);
    strcpy_s(var->value,value); var->text=var->value;
}
void __fastcall variable_number(void* self,void*,int) {
    auto* var=reinterpret_cast<FakeVariable*>(static_cast<char*>(self)-0x18); strcpy_s(var->value,"wrong-overload");
}
void* variable_methods[7]={nullptr,reinterpret_cast<void*>(&variable_command),nullptr,nullptr,nullptr,nullptr,reinterpret_cast<void*>(&variable_name)};
void* variable_setters[4]={reinterpret_cast<void*>(&variable_number),reinterpret_cast<void*>(&variable_number),reinterpret_cast<void*>(&variable_number),reinterpret_cast<void*>(&variable_set)};
struct VariableInit { VariableInit() { server_variable.table=variable_methods; server_variable.setter_table=variable_setters; server_variable.parent=&server_variable; server_variable.text=server_variable.value; } } variable_init;
static_assert(offsetof(FakeVariable,parent)==0x1c && offsetof(FakeVariable,text)==0x24);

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
        if(std::strcmp(name,"mm_dedicated_force_servers")==0) return reinterpret_cast<FakeCommandBase*>(&server_variable);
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
        const bool disconnect = std::strcmp(name, "disconnect") == 0;
        if ((!disconnect && std::strcmp(name, "gameui_activate") != 0) || mode == 2) return nullptr;
        if (mode == 3) return &wrong_name;
        if (mode == 4) return &non_command;
        return disconnect ? &disconnect_command : &command;
    }
};
FakeCvar cvar;
}

extern "C" __declspec(dllexport) void* __cdecl CreateInterface(const char* name, int*) {
    return mode != 1 && std::strcmp(name, "VEngineCvar007") == 0 ? &cvar : nullptr;
}

extern "C" __declspec(dllexport) void __cdecl FakeSetMode(int value) { mode = value; }
extern "C" __declspec(dllexport) const char* __cdecl FakeServerOverride() { return server_variable.value; }
extern "C" __declspec(dllexport) void __cdecl FakeChangeOverride(const char* value) { strcpy_s(server_variable.value,value); }
extern "C" __declspec(dllexport) int __cdecl FakeDispatches() { return dispatches; }
extern "C" __declspec(dllexport) int __cdecl FakeDisconnectDispatches() { return disconnect_dispatches; }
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
