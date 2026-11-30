#include "game/game_ui.h"
#include <cstring>
#include <windows.h>

namespace lobbyscreening {
namespace {

constexpr char command_name[] = "gameui_activate";
constexpr char lobby_command_name[] = "lobbyshield";
ConsoleCallback console_callback = nullptr;
std::string original_server_override, current_server_override;

struct CommandArguments {
    int argc = 0;
    int argv0_size = 0;
    char command_text[512]{};
    char argv_text[512]{};
    const char* argv[64]{};
};

class LobbyCommand {
public:
    virtual ~LobbyCommand() = default;
    virtual bool IsCommand() const { return true; }
    virtual bool IsFlagSet(int flag) const { return (flags_ & flag) != 0; }
    virtual void AddFlags(int flags) { flags_ |= flags; }
    virtual void RemoveFlags(int flags) { flags_ &= ~flags; }
    virtual int GetFlags() const { return flags_; }
    virtual const char* GetName() const { return name_; }
    virtual const char* GetHelpText() const { return help_; }
    virtual bool IsRegistered() const { return registered_; }
    virtual int GetDLLIdentifier() const { return -1; }
    virtual void Create(const char*, const char*, int) {}
    virtual void Init() {}
    virtual int AutoCompleteSuggest(const char*, void*) { return 0; }
    virtual bool CanAutoComplete() { return false; }
    virtual void Dispatch(const CommandArguments& arguments);
    void mark_registered() { registered_ = true; }
private:
    LobbyCommand* next_ = nullptr;
    bool registered_ = false;
    const char* name_ = lobby_command_name;
    const char* help_ = "Open, close or toggle Lobby Screening: lobbyshield [open|close|toggle]";
    int flags_ = 0;
    void* callback_storage_ = nullptr;
    void* completion_storage_ = nullptr;
    unsigned char callback_flags_ = 0;
};

static_assert(sizeof(LobbyCommand) == 36, "Unexpected Source ConCommand layout");
LobbyCommand lobby_command;
bool registration_attempted = false;
CommandRegistration registration_result = CommandRegistration::Unavailable;

void LobbyCommand::Dispatch(const CommandArguments& arguments) {
    __try {
        if (!console_callback) return;
        if (arguments.argc == 1) console_callback(ConsoleAction::Open);
        else if (arguments.argc == 2 && arguments.argv[1]) {
            if (_stricmp(arguments.argv[1], "open") == 0) console_callback(ConsoleAction::Open);
            else if (_stricmp(arguments.argv[1], "close") == 0) console_callback(ConsoleAction::Close);
            else if (_stricmp(arguments.argv[1], "toggle") == 0) console_callback(ConsoleAction::Toggle);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool executable(const void* address) {
    MEMORY_BASIC_INFORMATION info{};
    if (!address || VirtualQuery(address, &info, sizeof(info)) != sizeof(info) || info.State != MEM_COMMIT ||
        (info.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
    return (info.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

bool method(void* object, unsigned int index, void** result) {
    __try {
        if (!object) return false;
        auto table = *reinterpret_cast<void***>(object);
        if (!table) return false;
        *result = table[index];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return executable(*result);
}

void* find(void* object, unsigned int index, const char* name) {
    void* entry = nullptr;
    if (!method(object, index, &entry)) return nullptr;
    __try {
        using Find = void* (__thiscall*)(void*, const char*);
        return reinterpret_cast<Find>(entry)(object, name);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool lookup(void* object, unsigned int index, const char* name, void** result) {
    void* entry = nullptr;
    if (!method(object, index, &entry)) return false;
    __try {
        using Find = void* (__thiscall*)(void*, const char*);
        *result = reinterpret_cast<Find>(entry)(object, name);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool has_name(void* object, const char* expected) {
    void* entry = nullptr;
    if (!method(object, 6, &entry)) return false;
    __try {
        using GetName = const char* (__thiscall*)(void*);
        const char* actual = reinterpret_cast<GetName>(entry)(object);
        return actual && std::strncmp(actual, expected, std::strlen(expected) + 1) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool is_command(void* object) {
    void* entry = nullptr;
    if (!method(object, 1, &entry)) return false;
    __try {
        using IsCommand = bool (__thiscall*)(void*);
        return reinterpret_cast<IsCommand>(entry)(object);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void* from_factory(HMODULE module) {
    if (!module) return nullptr;
    auto entry = GetProcAddress(module, "CreateInterface");
    if (!entry) return nullptr;
    __try {
        using Factory = void* (__cdecl*)(const char*, int*);
        return reinterpret_cast<Factory>(entry)("VEngineCvar007", nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

void* from_export(HMODULE module, const char* name) {
    if (!module) return nullptr;
    auto entry = GetProcAddress(module, name);
    if (!entry) return nullptr;
    __try {
        return *reinterpret_cast<void**>(entry);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool valid_cvar(void* object) {
    return has_name(find(object, 10, "hostip"), "hostip");
}

void* resolve_cvar() {
    HMODULE engine = GetModuleHandleW(L"engine.dll");
    HMODULE vstdlib = GetModuleHandleW(L"vstdlib.dll");
    void* candidate = from_export(engine, "g_pCVar");
    if (valid_cvar(candidate)) return candidate;
    candidate = from_export(engine, "cvar");
    if (valid_cvar(candidate)) return candidate;
    candidate = from_factory(engine);
    if (valid_cvar(candidate)) return candidate;
    candidate = from_factory(vstdlib);
    return valid_cvar(candidate) ? candidate : nullptr;
}

bool dispatch(void* command, const char* name) {
    void* entry = nullptr;
    if (!method(command, 14, &entry)) return false;
    CommandArguments arguments;
    arguments.argc = 1;
    const auto length = std::strlen(name);
    if (length >= sizeof(arguments.command_text)) return false;
    arguments.argv0_size = static_cast<int>(length);
    std::memcpy(arguments.command_text, name, length + 1);
    std::memcpy(arguments.argv_text, name, length + 1);
    arguments.argv[0] = arguments.argv_text;
    __try {
        using Dispatch = void (__thiscall*)(void*, const CommandArguments&);
        reinterpret_cast<Dispatch>(entry)(command, arguments);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool convar_text(void* variable,char* output,std::size_t size) {
    if(!has_name(variable,"mm_dedicated_force_servers") || is_command(variable)) return false;
    __try {
        auto* parent=*reinterpret_cast<char**>(static_cast<char*>(variable)+0x1c);
        if(!parent) return false;
        const char* value=*reinterpret_cast<const char**>(parent+0x24);
        return value && strnlen_s(value,size)<size && strcpy_s(output,size,value)==0;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool convar_set(void* variable,const char* value) {
    void* setter=nullptr;
    auto* interface=static_cast<char*>(variable)+0x18; // IConVar, separate from ConCommandBase.
    // The shipped x86 MSVC table orders the four SetValue overloads as
    // Color, int, float, string. Slot 3 forwards to parent->InternalSetValue.
    if(!method(interface,3,&setter)) return false;
    __try { using Set=void(__thiscall*)(void*,const char*); reinterpret_cast<Set>(setter)(interface,value); return true; }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

}

bool activate_game_ui() {
    void* cvar = resolve_cvar();
    if (!cvar) return false;
    void* command = find(cvar, 14, command_name);
    return has_name(command, command_name) && is_command(command) && dispatch(command, command_name);
}

bool disconnect_game() {
    void* cvar = resolve_cvar();
    if (!cvar) return false;
    constexpr char name[] = "disconnect";
    void* command = find(cvar, 14, name);
    return has_name(command, name) && is_command(command) && dispatch(command, name);
}

bool override_dedicated_server(const std::string& address) {
    if(address.empty() || address.size()>64 || address.find_first_not_of("0123456789.:")!=std::string::npos) return false;
    void* variable=find(resolve_cvar(),10,"mm_dedicated_force_servers");
    char before[4096]{},after[4096]{};
    if(!convar_text(variable,before,sizeof(before))) return false;
    if(!current_server_override.empty() && current_server_override!=before) return false;
    if(current_server_override.empty()) original_server_override=before;
    current_server_override=address;
    if(!convar_set(variable,address.c_str()) || !convar_text(variable,after,sizeof(after)) || address!=after) {
        // A failed read-back must not discard the value needed for restoration.
        convar_set(variable,original_server_override.c_str());
        if(convar_text(variable,after,sizeof(after)) && original_server_override==after) { current_server_override.clear(); original_server_override.clear(); }
        return false;
    }
    return true;
}
bool restore_dedicated_server() {
    if(current_server_override.empty()) return true;
    void* variable=find(resolve_cvar(),10,"mm_dedicated_force_servers");
    char value[4096]{};
    if(!convar_text(variable,value,sizeof(value))) return false;
    if(current_server_override==value && !convar_set(variable,original_server_override.c_str())) return false;
    current_server_override.clear(); original_server_override.clear(); return true;
}

CommandRegistration register_lobby_command(ConsoleCallback callback) {
    if (registration_attempted) return registration_result;
    if (!callback) return CommandRegistration::Failed;
    void* cvar = resolve_cvar();
    if (!cvar) return CommandRegistration::Unavailable;
    void* existing = nullptr;
    if (!lookup(cvar, 10, lobby_command_name, &existing)) return CommandRegistration::Unavailable;
    if (existing) {
        registration_attempted = true;
        registration_result = CommandRegistration::NameConflict;
        return registration_result;
    }
    void* entry = nullptr;
    if (!method(cvar, 6, &entry)) return CommandRegistration::Unavailable;
    console_callback = callback;
    registration_attempted = true;
    registration_result = CommandRegistration::Failed;
    __try {
        using Register = void (__thiscall*)(void*, void*);
        reinterpret_cast<Register>(entry)(cvar, &lobby_command);
        lobby_command.mark_registered();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return registration_result;
    }
    if (lookup(cvar, 10, lobby_command_name, &existing) && existing == &lobby_command && has_name(existing, lobby_command_name))
        registration_result = CommandRegistration::Registered;
    return registration_result;
}

}
