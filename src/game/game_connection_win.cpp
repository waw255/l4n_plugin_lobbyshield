#include "game/game_connection.h"
#include "steam/l4d2_protocol.h"
#include <array>
#include <fstream>
#include <vector>
#include <windows.h>
#include <bcrypt.h>

namespace lobbyscreening {
namespace {
bool local_read(std::uintptr_t address, void* destination, std::size_t size) {
    SIZE_T copied = 0;
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), destination, size, &copied) && copied == size;
}
bool fingerprint_matches(const std::filesystem::path& path, const std::array<unsigned char, 32>& expected) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return false;
    DWORD length = 0, written = 0;
    bool ok = BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&length), sizeof(length), &written, 0) >= 0;
    std::vector<unsigned char> object(ok ? length : 0);
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (ok) ok = BCryptCreateHash(algorithm, &hash, object.data(), length, nullptr, 0, 0) >= 0;
    std::ifstream input(path, std::ios::binary);
    ok = ok && static_cast<bool>(input);
    std::array<char, 65536> buffer{};
    while (ok && input) {
        input.read(buffer.data(), buffer.size());
        const auto size = input.gcount();
        if (size > 0) ok = BCryptHashData(hash, reinterpret_cast<PUCHAR>(buffer.data()), static_cast<ULONG>(size), 0) >= 0;
    }
    std::array<unsigned char, 32> digest{};
    ok = ok && input.eof() && !input.bad() && BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0 && digest == expected;
    if (hash) BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return ok;
}
}

bool supported_engine_file(const std::filesystem::path& path) {
    return fingerprint_matches(path, {
        0xd4,0x51,0x80,0x07,0x29,0x32,0x2f,0x25,0xbf,0xc6,0x5d,0x58,0xa4,0x08,0xed,0xb4,
        0xf4,0x24,0x3a,0x8e,0xa8,0xc2,0x6f,0xab,0xcc,0xbb,0xa4,0xbc,0x7e,0xcc,0x1d,0xb3});
}

bool supported_matchmaking_file(const std::filesystem::path& path) {
    return fingerprint_matches(path, {
        0x0d,0x2f,0xca,0xea,0x52,0x02,0x57,0xcf,0x31,0xcb,0xb6,0x93,0x0a,0x01,0x58,0xa6,
        0xd2,0x6b,0x22,0x58,0xef,0xf1,0x2e,0xa3,0xfa,0x7e,0x0f,0x30,0x4c,0xe0,0x82,0xde});
}

bool supported_game_ui_file(const std::filesystem::path& path) {
    return fingerprint_matches(path, {
        0x32,0x1e,0xc9,0xb5,0x86,0x55,0x82,0x33,0x0a,0xf6,0x1e,0x81,0xeb,0x34,0x7d,0xa3,
        0x1c,0xc2,0x13,0xcc,0x6c,0x95,0xb8,0x0d,0x6d,0x98,0x17,0x0b,0x8a,0x5f,0xbb,0x40});
}

namespace {
std::uintptr_t matchmaking_base() {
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
    return supported && validate_matchmaking_layout(local_read, base) ? base : 0;
}
struct RawJoinProfile { std::uint32_t version = 0; std::uint64_t dlc = 0; char update[65]{}; };
bool local_join_profile(std::uintptr_t base, RawJoinProfile& out) {
    // Same three read-only sources used by the verified native serializer and
    // InitializeGameSettings. Kept behind its SHA-256/layout gate, not guessed
    // from an app build ID or a captured user's packet.
    __try {
        const auto services = *reinterpret_cast<std::uintptr_t*>(base + 0x649c4);
        const auto title = *reinterpret_cast<std::uintptr_t*>(services + 0x54);
        if (!title) return false;
        const auto table = *reinterpret_cast<std::uintptr_t**>(title);
        using Version = std::uint32_t (__thiscall*)(void*);
        using Dlc = std::uint64_t (__cdecl*)();
        using Update = const char* (__cdecl*)();
        out.version = reinterpret_cast<Version>(table[5])(reinterpret_cast<void*>(title));
        out.dlc = reinterpret_cast<Dlc>(base + 0x9400)();
        const auto value = reinterpret_cast<Update>(base + 0x94f0)();
        return value && strnlen_s(value, sizeof(out.update)) < sizeof(out.update) &&
            strcpy_s(out.update, value) == 0 && out.version != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
std::optional<HostProfile> session_gameplay(std::uintptr_t base, std::uintptr_t session) {
    std::uint32_t values = 0;
    // Both verified GetSessionSettings getters return session + 8.
    if (!session || !local_read(session + 8, &values, sizeof(values)) || !values) return std::nullopt;
    using String = const char* (__thiscall*)(void*, const char*, const char*);
    using Integer = int (__thiscall*)(void*, const char*, int);
    const auto get_string = reinterpret_cast<String>(base + 0x31ee0);
    const auto get_integer = reinterpret_cast<Integer>(base + 0x30c10);
    const auto text = [&](const char* key, std::string& output) {
        const auto pointer = reinterpret_cast<std::uintptr_t>(get_string(reinterpret_cast<void*>(values), key, ""));
        output.clear();
        for (std::size_t index = 0; index <= 255; ++index) {
            char ch = 0;
            if (!local_read(pointer + index, &ch, 1)) return false;
            if (!ch) return true;
            output.push_back(ch);
        }
        return false;
    };
    HostProfile profile;
    if (!text("game/mode", profile.mode) || !text("game/difficulty", profile.difficulty) ||
        !text("game/campaign", profile.host_campaign) || !text("options/server", profile.server_type) ||
        profile.mode.empty() || profile.host_campaign.empty()) return std::nullopt;
    for (auto* field : {&profile.mode, &profile.difficulty, &profile.server_type})
        for (auto& ch : *field) if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
    if (profile.difficulty.empty()) profile.difficulty = "normal";
    if (profile.server_type == "listen") profile.server_type = "local";
    profile.chapter = get_integer(reinterpret_cast<void*>(values), "game/chapter", 1);
    if (profile.chapter < 1 || profile.chapter > 250) return std::nullopt;
    return profile;
}

std::uintptr_t search_failure_window() {
    const auto module=GetModuleHandleW(L"GameUI.dll");
    if(!module) return 0;
    static HMODULE checked=nullptr;
    static bool supported=false;
    if(checked!=module) {
        checked=module;
        wchar_t path[32768]{};
        const auto size=GetModuleFileNameW(module,path,static_cast<DWORD>(std::size(path)));
        supported=size && size<std::size(path) && supported_game_ui_file(path);
    }
    const auto base=reinterpret_cast<std::uintptr_t>(module);
    const auto match=matchmaking_base();
    std::uint32_t panel=0,framework=0,ui_framework=0;
    if(!supported || !match || !validate_lobby_ui_layout(local_read,base) ||
       !local_read(base+0x1ffb10,&panel,sizeof(panel)) || !panel ||
       !local_read(base+0x22153c,&ui_framework,sizeof(ui_framework)) ||
       !local_read(match+0x7e508,&framework,sizeof(framework)) || !framework || framework!=ui_framework) return 0;
    using GetWindow=void*(__thiscall*)(void*,const int*);
    const auto get_window=reinterpret_cast<GetWindow>(base+0xa440);
    const int lobby_type=9,confirmation_type=12;
    const auto lobby=reinterpret_cast<std::uintptr_t>(get_window(reinterpret_cast<void*>(panel),&lobby_type));
    const auto confirmation=reinterpret_cast<std::uintptr_t>(get_window(reinterpret_cast<void*>(panel),&confirmation_type));
    return native_search_failure_dialog(local_read,base,lobby,confirmation)?confirmation:0;
}
}

bool read_lab_join_profile(L4d2JoinProfile& profile, std::string& error) {
    const auto base = matchmaking_base();
    RawJoinProfile value;
    if (!base || !local_join_profile(base, value)) {
        error = "当前客户端的 L4D2 握手身份尚未通过只读校验；仍可观察 Steam 大厅。";
        return false;
    }
    profile = {value.version, value.dlc, value.update}; error.clear(); return true;
}

bool dismiss_native_search_failure() {
    const auto confirmation=search_failure_window();
    if(!confirmation) return true;
    // This is the game's own Cancel command. Never accept the fallback that
    // silently changes an official/community search into another server type.
    using Command=void(__thiscall*)(void*,const char*);
    const auto base=reinterpret_cast<std::uintptr_t>(GetModuleHandleW(L"GameUI.dll"));
    reinterpret_cast<Command>(base+0x56f60)(reinterpret_cast<void*>(confirmation),"cancel");
    return true;
}

std::optional<HostProfile> read_native_gameplay(std::uintptr_t session) {
    const auto base = matchmaking_base();
    if (!base) return std::nullopt;
    const auto native = read_native_session(local_read, base);
    if (!native.available || !session || native.session != session) return std::nullopt;
    return session_gameplay(base, session);
}

GameConnectionSnapshot sample_game_connection() {
    GameConnectionSnapshot unavailable;
    unavailable.sampled_ms = GetTickCount64();
    HMODULE engine = GetModuleHandleW(L"engine.dll");
    if (!engine) { unavailable.reason = "游戏尚未加载 engine.dll。"; return unavailable; }
    static HMODULE checked_module = nullptr;
    static bool supported = false;
    if (checked_module != engine) {
        checked_module = engine;
        wchar_t path[32768]{};
        const auto size = GetModuleFileNameW(engine, path, static_cast<DWORD>(std::size(path)));
        supported = size && size < std::size(path) && supported_engine_file(path);
    }
    if (!supported) { unavailable.reason = "此 engine.dll 版本尚未验证，连接和质量显示未知。"; return unavailable; }
    const auto base = reinterpret_cast<std::uintptr_t>(engine);
    if (!validate_engine_layout(local_read, base)) { unavailable.reason = "引擎接口校验不匹配，已停止采样。"; return unavailable; }
    auto result = read_game_connection(local_read, base, GetTickCount64());
    const auto match_base = matchmaking_base();
    if (match_base) {
        const auto native = read_native_session(local_read, match_base);
        result.native_session = native.session;
        if (native.available) {
            result.native_available = true;
            result.native_host = native.host;
            result.native_state = native.state;
            result.identity.native_lobby = native.lobby;
            result.native_game_started = native.game_started;
            if(native.host && native.session && !native.game_started)
                result.native_search_failed=search_failure_window()!=0;
            result.native_gameplay = session_gameplay(match_base, native.session);
        }
    }
    return result;
}

}
