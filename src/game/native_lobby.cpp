#include "game/native_lobby.h"
#include "game/game_ui.h"
#include <cstring>
#include <vector>

namespace lobbyscreening {

std::vector<NativeLobbySetting> native_gameplay_settings(const HostProfile& profile, NativeLobbyAction action) {
    if (action != NativeLobbyAction::Create && action != NativeLobbyAction::Update) return {};
    // UpdateSessionSettings uses KeyValues::MergeFrom(MERGE_KV_UPDATE).
    // It reads an Update child of the payload, not the payload's own name.
    const std::string prefix = action == NativeLobbyAction::Update ? "update/" : "";
    return {
        {prefix + "game/mode", profile.mode},
        {prefix + "game/difficulty", profile.difficulty},
        {prefix + "game/campaign", profile.host_campaign},
        {prefix + "game/chapter", profile.chapter},
        {prefix + "options/server", profile.server_type == "local" ? std::string("listen") : profile.server_type},
        // An old group reservation must not force a later official/local start.
        // GroupStart writes its frozen target after this gameplay envelope.
        {prefix + "options/serverlist", std::string{}}
    };
}

namespace {
bool read_memory(std::uintptr_t address, void* output, std::size_t size) {
    SIZE_T copied = 0;
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), output, size, &copied) && copied == size;
}
bool bytes(std::uintptr_t address, std::initializer_list<unsigned char> expected) {
    unsigned char actual[32]{};
    return expected.size() <= sizeof(actual) && read_memory(address, actual, expected.size()) && std::equal(expected.begin(), expected.end(), actual);
}
std::uintptr_t module_base() {
    HMODULE module = GetModuleHandleW(L"matchmaking.dll");
    if (!module) return 0;
    static HMODULE checked = nullptr;
    static bool supported = false;
    if (checked != module) {
        checked = module;
        wchar_t path[32768]{};
        const auto size = GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)));
        supported = size && size < std::size(path) && supported_matchmaking_file(path);
    }
    const auto base = reinterpret_cast<std::uintptr_t>(module);
    if (!supported || !validate_matchmaking_layout(read_memory, base)) return 0;
    // All KeyValues operations use the game's own allocator, constructor and deleteThis.
    if (!bytes(base + 0x305a0, {0x55,0x8b,0xec,0xff,0x15}) ||
        !bytes(base + 0x309b0, {0x55,0x8b,0xec,0x8a,0x55,0x10,0x33,0xc0,0x56,0x8b,0xf1}) ||
        !bytes(base + 0x30e40, {0x55,0x8b,0xec,0x8b,0x45,0x08,0x56,0x6a,0x01}) ||
        !bytes(base + 0x31230, {0x56,0x8b,0xf1,0x85,0xf6,0x74,0x31})) return 0;
    return base;
}
void* current_session(void* framework) {
    using Get = void* (__thiscall*)(void*);
    return reinterpret_cast<Get>((*static_cast<void***>(framework))[9])(framework);
}
void* new_values(std::uintptr_t base, const char* name) {
    using Allocate = void* (__cdecl*)(std::size_t);
    using Construct = void* (__thiscall*)(void*, const char*, void*, bool);
    void* storage = reinterpret_cast<Allocate>(base + 0x305a0)(44);
    return storage ? reinterpret_cast<Construct>(base + 0x309b0)(storage, name, nullptr, false) : nullptr;
}
void set_value(std::uintptr_t base, void* values, const char* key, const std::string& value) {
    using Set = void (__thiscall*)(void*, const char*, const char*);
    reinterpret_cast<Set>(base + 0x30e40)(values, key, value.c_str());
}
void delete_values(std::uintptr_t base, void* values) {
    using Delete = void (__thiscall*)(void*);
    reinterpret_cast<Delete>(base + 0x31230)(values);
}
bool valid_profile(const HostProfile& profile) {
    SearchOptions options;
    options.mode = profile.mode; options.difficulty = profile.difficulty;
    std::string error;
    return valid_search_options(options, error) && !profile.mode.empty() && !profile.difficulty.empty() &&
        !profile.host_campaign.empty() && profile.host_campaign.size() <= 255 && profile.host_campaign.find('\0') == std::string::npos &&
        (profile.server_type == "official" || profile.server_type == "dedicated" || profile.server_type == "local" || profile.server_type == "group") &&
        profile.chapter >= 1 && profile.chapter <= 250;
}
void set_gameplay(std::uintptr_t base, void* values, const HostProfile& profile, NativeLobbyAction action) {
    using SetInteger = void (__thiscall*)(void*, const char*, int);
    for (const auto& setting : native_gameplay_settings(profile, action)) {
        if (const auto* number = std::get_if<int>(&setting.value))
            reinterpret_cast<SetInteger>(base + 0x30f40)(values, setting.key.c_str(), *number);
        else set_value(base, values, setting.key.c_str(), std::get<std::string>(setting.value));
    }
}
std::uintptr_t lobby_ui_base(std::uint32_t framework) {
    HMODULE module = GetModuleHandleW(L"GameUI.dll");
    if (!module) return 0;
    static HMODULE checked = nullptr;
    static bool supported = false;
    if (checked != module) {
        checked = module;
        wchar_t path[32768]{};
        const auto size = GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)));
        supported = size && size < std::size(path) && supported_game_ui_file(path);
    }
    const auto base = reinterpret_cast<std::uintptr_t>(module);
    std::uint32_t ui_framework = 0, panel = 0, table = 0;
    if (!supported || !validate_lobby_ui_layout(read_memory, base) ||
        !read_memory(base + 0x22153c, &ui_framework, sizeof(ui_framework)) || ui_framework != framework ||
        !read_memory(base + 0x1ffb10, &panel, sizeof(panel)) || !panel ||
        !read_memory(panel, &table, sizeof(table)) || table < base || table >= base + 0x263000) return 0;
    return base;
}
}

bool native_lobby_available() { return module_base() != 0; }

NativeLobbyResult execute_native_lobby(const NativeLobbyRequest& request) {
    NativeLobbyResult result;
    result.action = request.action;
    if(request.action==NativeLobbyAction::RestoreServer) {
        result.success=restore_dedicated_server();
        if(!result.success) result.error="临时指定服务器尚未恢复。";
        return result;
    }
    const auto base = module_base();
    if (!base) { result.failure=NativeFailure::Unavailable; result.error = "当前游戏的原生大厅接口未通过版本校验。"; return result; }
    std::uint32_t framework_address = 0;
    if (!read_memory(base + 0x7e508, &framework_address, sizeof(framework_address)) || !framework_address) {
        result.error = "原生匹配框架尚未就绪。"; return result;
    }
    auto* framework = reinterpret_cast<void*>(framework_address);
    std::uint32_t framework_table = 0;
    if (!read_memory(framework_address, &framework_table, sizeof(framework_table)) || framework_table != base + 0x530e4) {
        result.failure=NativeFailure::Unavailable; result.error = "原生匹配框架类型不匹配。"; return result;
    }
    const auto ui_base = lobby_ui_base(framework_address);
    if (!ui_base) { result.failure=NativeFailure::Unavailable; result.error = "当前游戏的原生大厅界面未通过版本校验。"; return result; }
    void* session = current_session(framework);
    if (request.action == NativeLobbyAction::Create) {
        const auto game = sample_game_connection();
        if (session || !game.available || (!game.disconnected() && !game.background)) {
            result.failure=NativeFailure::Identity; result.error = "请先离开当前游戏或原生大厅，再创建大厅。"; return result;
        }
        const auto& profile = request.profile;
        if (!valid_profile(profile)) {
            result.failure=NativeFailure::Unavailable; result.error = "原生建房设置无效。"; return result;
        }
        void* values = new_values(base, "settings");
        if (!values) { result.error = "无法分配大厅设置。"; return result; }
        set_value(base, values, "system/network", "LIVE");
        set_value(base, values, "system/access", "public");
        set_gameplay(base, values, profile, NativeLobbyAction::Create);
        using Create = void (__thiscall*)(void*, void*);
        reinterpret_cast<Create>((*static_cast<void***>(framework))[12])(framework, values);
        delete_values(base, values);
        result.session = reinterpret_cast<std::uintptr_t>(current_session(framework));
        result.success = result.session != 0;
        if (!result.success) result.error = "游戏没有创建原生大厅会话。";
        return result;
    }
    const auto native = read_native_session(read_memory, base);
    if (!session || reinterpret_cast<std::uintptr_t>(session) != request.session) {
        result.failure=NativeFailure::Identity; result.error = "原生大厅会话已变化，已取消操作。"; return result;
    }
    result.session = request.session;
    if(request.action==NativeLobbyAction::Ready) {
        if(!native.available || native.host || native.state!=2 || !request.lobby || native.lobby!=request.lobby) {
            result.error="已离开等待大厅，取消自动准备。"; return result;
        }
        const auto steam=GetModuleHandleW(L"steam_api.dll");
        using User=void*(__cdecl*)(); using Id=std::uint64_t(__cdecl*)(void*);
        auto get_user=reinterpret_cast<User>(steam?GetProcAddress(steam,"SteamAPI_SteamUser_v021"):nullptr);
        auto get_id=reinterpret_cast<Id>(steam?GetProcAddress(steam,"SteamAPI_ISteamUser_GetSteamID"):nullptr);
        void* user=get_user?get_user():nullptr; const auto id=user&&get_id?get_id(user):0;
        if(!id) { result.error="Steam 尚未提供本机玩家 ID。"; return result; }
        void* values=new_values(base,"Game::Ready");
        if(!values) { result.error="无法分配准备指令。"; return result; }
        set_value(base,values,"run","host"); set_value(base,values,"xuid",std::to_string(id)); set_value(base,values,"ready","yes");
        using Command=void(__thiscall*)(void*,void*);
        reinterpret_cast<Command>((*static_cast<void***>(session))[3])(session,values); delete_values(base,values);
        result.success=true; return result;
    }
    if (request.action == NativeLobbyAction::Leave) {
        if (request.lobby && (!native.available || native.lobby != request.lobby)) {
            result.failure=NativeFailure::Identity; result.error = "原生大厅 ID 已变化，已取消离开操作。"; return result;
        }
        // Use the game's complete leave callback so pregame UI is closed as well.
        using Leave = void (__cdecl*)();
        restore_dedicated_server();
        reinterpret_cast<Leave>(ui_base + 0x4aba0)();
        result.success = current_session(framework) != session;
        if (!result.success) result.error = "游戏未确认大厅已关闭。";
        return result;
    }
    if (!native.available || !native.host || !request.lobby || native.lobby != request.lobby) {
        result.failure=NativeFailure::Identity; result.error = "当前不是已就绪的原生房主大厅。"; return result;
    }
    if (request.action == NativeLobbyAction::Cancel) {
        restore_dedicated_server();
        if (native.state == 2) { result.success = dismiss_native_search_failure(); return result; }
        if (native.state != 3 && native.state != 5) { result.error = "游戏已进入连接阶段，等待确认当前连接。"; return result; }
        void* values = new_values(base, "Cancel");
        if (!values) { result.error = "无法分配取消指令。"; return result; }
        using Command = void (__thiscall*)(void*, void*);
        reinterpret_cast<Command>((*static_cast<void***>(session))[3])(session, values);
        delete_values(base, values);
        const auto after = read_native_session(read_memory, base);
        result.success = after.available && after.session == request.session && after.lobby == request.lobby && after.state == 2;
        if(result.success) result.success=dismiss_native_search_failure();
        if (!result.success) result.error = "原生大厅尚未确认取消完成。";
        return result;
    }
    if (native.state != 2) { result.error = "等待原生大厅返回就绪状态。"; return result; }
    if (request.action == NativeLobbyAction::GroupStart) {
        if (!request.server.valid() || (request.profile.server_type != "group" && request.profile.server_type != "dedicated") || !valid_profile(request.profile)) { result.failure=NativeFailure::Unavailable; result.error = "指定服务器参数无效。"; return result; }
        void* update = new_values(base, "settings");
        if (!update) { result.error = "无法分配组选服设置。"; return result; }
        set_gameplay(base, update, request.profile, NativeLobbyAction::Update);
        if(request.profile.server_type=="group") set_value(base, update, "update/Options/serverlist", endpoint_text(request.server));
        else if(!override_dedicated_server(endpoint_text(request.server))) {
            delete_values(base,update); result.error="游戏未接受临时指定服务器，已取消本次开局。"; return result;
        }
        using Update = void (__thiscall*)(void*, void*);
        reinterpret_cast<Update>((*static_cast<void***>(session))[2])(session, update);
        delete_values(base, update);
        if (current_session(framework) != session) { result.failure=NativeFailure::Identity; result.error = "组选服时大厅会话已变化。"; return result; }
    }
    if (request.action == NativeLobbyAction::Update) {
        if (!valid_profile(request.profile)) { result.failure=NativeFailure::Unavailable; result.error = "大厅玩法设置无效。"; return result; }
        void* values = new_values(base, "settings");
        if (!values) { result.error = "无法分配玩法设置。"; return result; }
        set_gameplay(base, values, request.profile, NativeLobbyAction::Update);
        using Update = void (__thiscall*)(void*, void*);
        reinterpret_cast<Update>((*static_cast<void***>(session))[2])(session, values);
        delete_values(base, values);
        if (current_session(framework) != session) { result.failure=NativeFailure::Identity; result.error = "大厅会话已变化。"; return result; }
        result.gameplay = read_native_gameplay(request.session);
        if (result.gameplay) result.gameplay->group_servers = request.profile.group_servers;
        result.completed_ms = GetTickCount64();
        const auto& wanted = request.profile;
        result.success = result.gameplay && _stricmp(result.gameplay->mode.c_str(), wanted.mode.c_str()) == 0 &&
            _stricmp(result.gameplay->difficulty.c_str(), wanted.difficulty.c_str()) == 0 &&
            _stricmp(result.gameplay->host_campaign.c_str(), wanted.host_campaign.c_str()) == 0 &&
            result.gameplay->server_type == wanted.server_type && result.gameplay->chapter == wanted.chapter;
        if (!result.success) {
            result.failure=result.gameplay?NativeFailure::Unavailable:NativeFailure::Identity;
            result.error = "游戏未接受全部玩法设置，已显示原生大厅的实际设置。";
        }
        return result;
    }
    void* values = new_values(base, "Start");
    if (!values) { result.error = "无法分配开局指令。"; return result; }
    using Command = void (__thiscall*)(void*, void*);
    reinterpret_cast<Command>((*static_cast<void***>(session))[3])(session, values);
    delete_values(base, values);
    result.success = true;
    return result;
}
}
