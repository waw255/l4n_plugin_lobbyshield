#include "plugin/l4n_plugin.h"
#include "core/hosting.h"
#include "core/entry_check.h"
#include "../fixtures/l4d2_packets.h"
#include "storage/config.h"
#include "ui/theme/theme.h"
#include "server/server_group.h"
#include "game/native_lobby.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <d3d9.h>
#include <imm.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include <utility>
#include <windows.h>

int forwarded_mouse_down = 0;
int forwarded_mouse_up = 0;
int fixture_restores = 0;

namespace {
lobbyscreening::GameConnectionSnapshot fixture_game;
void (__cdecl* fixture_room)(bool,bool) = nullptr;
int fixture_starts=0,fixture_cancels=0,fixture_disconnects=0;
int fixture_start_failures=0;
int fixture_creates=0,fixture_create_failures=0;
int fixture_channel_joins=0;
std::uint64_t fixture_channel_target=0;
bool fixture_channel_join_success=true;
lobbyscreening::NativeFailure fixture_failure=lobbyscreening::NativeFailure::Retry;
bool fixture_silent_start=false;
bool fixture_sampling_gap=false;
bool fixture_packets=true;
bool fixture_hold_search_failure=false;
int fixture_samples=0;
std::vector<std::uint64_t> fixture_start_times;
}
extern "C" __declspec(dllexport) bool __cdecl ChannelFixtureJoin(std::uint64_t lobby) {
    ++fixture_channel_joins; fixture_channel_target=lobby; return fixture_channel_join_success;
}
extern "C" __declspec(dllexport) const lobbyscreening::GameConnectionSnapshot* __cdecl HostingFixtureSample() {
    ++fixture_samples;
    if(fixture_packets) ++fixture_game.received_bytes;
    if(fixture_sampling_gap) {
        static lobbyscreening::GameConnectionSnapshot missing;
        missing=fixture_game; missing.available=missing.native_available=false; return &missing;
    }
    return &fixture_game;
}
extern "C" __declspec(dllexport) bool __cdecl HostingFixtureDisconnect() {
    ++fixture_disconnects; fixture_game={}; fixture_game.available=fixture_game.native_available=true;
    fixture_game.signon=0; if(fixture_room) fixture_room(false,true); return true;
}
extern "C" __declspec(dllexport) void __cdecl HostingFixtureExecute(const lobbyscreening::NativeLobbyRequest* request,lobbyscreening::NativeLobbyResult* result) {
    using namespace lobbyscreening;
    result->action=request->action;
    if(request->action==NativeLobbyAction::RestoreServer)++fixture_restores;
    if(request->action==NativeLobbyAction::Create) {
        ++fixture_creates;
        if(fixture_create_failures>0) { --fixture_create_failures; result->error="fixture lobby creation failed"; return; }
        fixture_game.available=fixture_game.native_available=true; fixture_game.native_host=true;
        fixture_game.native_state=2; fixture_game.native_session=1234;
        fixture_game.identity.native_lobby=109775241300000123ULL; fixture_game.signon=0;
        fixture_game.native_gameplay=request->profile;
        if(fixture_room) fixture_room(true,true);
    } else if(request->action==NativeLobbyAction::Update) fixture_game.native_gameplay=request->profile;
    else if(request->action==NativeLobbyAction::Start || request->action==NativeLobbyAction::GroupStart) {
        ++fixture_starts; fixture_start_times.push_back(GetTickCount64());
        if(fixture_start_failures>0) {
            --fixture_start_failures; result->failure=fixture_failure;
            result->error="fixture native start rejected before session read"; return;
        }
        if(!fixture_silent_start) fixture_game.native_state=3;
    } else if(request->action==NativeLobbyAction::Cancel) {
        ++fixture_cancels; fixture_game.native_state=2; fixture_game.signon=0; fixture_game.identity.channel=0;
        if(!fixture_hold_search_failure) fixture_game.native_search_failed=false;
    } else if(request->action==NativeLobbyAction::Leave) HostingFixtureDisconnect();
    result->success=true; result->session=fixture_game.native_session;
    if(request->action==NativeLobbyAction::Update) result->gameplay=fixture_game.native_gameplay;
}

LRESULT CALLBACK test_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_LBUTTONDOWN) ++forwarded_mouse_down;
    if (message == WM_LBUTTONUP) ++forwarded_mouse_up;
    return DefWindowProcW(window, message, wparam, lparam);
}

LRESULT CALLBACK test_ansi_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    return DefWindowProcA(window, message, wparam, lparam);
}

bool capture_pixels(IDirect3DDevice9* device, std::vector<std::uint32_t>& pixels, UINT& width, UINT& height) {
    IDirect3DSurface9* target = nullptr;
    IDirect3DSurface9* copy = nullptr;
    if (FAILED(device->GetRenderTarget(0, &target))) return false;
    D3DSURFACE_DESC description{};
    const bool created = SUCCEEDED(target->GetDesc(&description)) &&
        SUCCEEDED(device->CreateOffscreenPlainSurface(description.Width, description.Height, description.Format, D3DPOOL_SYSTEMMEM, &copy, nullptr)) &&
        SUCCEEDED(device->GetRenderTargetData(target, copy));
    target->Release();
    if (!created) { if (copy) copy->Release(); return false; }
    D3DLOCKED_RECT locked{};
    if (FAILED(copy->LockRect(&locked, nullptr, D3DLOCK_READONLY))) { copy->Release(); return false; }
    width = description.Width;
    height = description.Height;
    pixels.resize(static_cast<std::size_t>(width) * height);
    for (UINT row = 0; row < height; ++row)
        std::memcpy(pixels.data() + static_cast<std::size_t>(row) * width,
                    static_cast<const char*>(locked.pBits) + row * locked.Pitch, width * sizeof(std::uint32_t));
    copy->UnlockRect();
    copy->Release();
    return true;
}

bool save_capture(const std::filesystem::path& path, const std::vector<std::uint32_t>& pixels, UINT width, UINT height) {
    BITMAPFILEHEADER header{};
    BITMAPINFOHEADER info{};
    header.bfType = 0x4d42;
    header.bfOffBits = sizeof(header) + sizeof(info);
    header.bfSize = header.bfOffBits + width * height * 4;
    info.biSize = sizeof(info);
    info.biWidth = static_cast<LONG>(width);
    info.biHeight = static_cast<LONG>(height);
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biCompression = BI_RGB;
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char*>(&header), sizeof(header));
    output.write(reinterpret_cast<const char*>(&info), sizeof(info));
    for (UINT row = height; row > 0; --row)
        output.write(reinterpret_cast<const char*>(pixels.data() + static_cast<std::size_t>(row - 1) * width), width * sizeof(std::uint32_t));
    return static_cast<bool>(output);
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 4 && argc != 5 && argc != 6 && argc != 7) return 1;
    const bool ansi_window = argc == 5 && std::wstring(argv[4]) == L"--ime-ansi";
    const bool ime_test = ansi_window || (argc == 5 && std::wstring(argv[4]) == L"--ime");
    const bool controls_test = argc == 5 && std::wstring(argv[4]) == L"--controls";
    const bool hotkey_restart_test = argc == 5 && std::wstring(argv[4]) == L"--hotkey-restart";
    const bool maximize_test = argc == 5 && std::wstring(argv[4]) == L"--maximize-restore";
    const bool profile_test = argc == 6 && std::wstring(argv[4]) == L"--profiles";
    const bool layout_test = argc == 6 && std::wstring(argv[4]) == L"--layout-check";
    const bool matching_test = (argc == 6 || argc == 7) && std::wstring(argv[4]) == L"--matching-check";
    const bool recovery_test = argc == 6 && std::wstring(argv[4]) == L"--hosting-recovery-check";
    const bool search_schedule_test = argc == 6 && std::wstring(argv[4]) == L"--search-scheduling-check";
    const bool channel_pipeline_test = argc==6 && std::wstring(argv[4])==L"--channel-pipeline-check";
    const bool background_test = argc==6 && std::wstring(argv[4])==L"--background-check";
    const bool channel_entry_test = argc == 6 && std::wstring(argv[4]) == L"--channel-entry-check";
    const bool hosting_test = recovery_test || (argc == 6 && std::wstring(argv[4]) == L"--hosting-check");
    const bool history_test = argc == 6 && std::wstring(argv[4]) == L"--server-history-check";
    const bool compact_preview = argc == 6 && std::wstring(argv[4]) == L"--compact-preview";
    const bool matching_preview = argc == 6 && std::wstring(argv[4]) == L"--matching-preview";
    const bool group_preview = argc == 6 && std::wstring(argv[4]) == L"--group-preview";
    const bool group_test = argc == 6 && std::wstring(argv[4]) == L"--group-check";
    const bool settings_preview = argc == 6 && std::wstring(argv[4]) == L"--settings-preview";
    HMODULE input_module = LoadLibraryW(argv[2]);
    if (!input_module) return 20;
    auto input_enabled = reinterpret_cast<bool (__cdecl*)()>(GetProcAddress(input_module, "FakeInputEnabled"));
    auto input_changes = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(input_module, "FakeInputChanges"));
    if (!input_enabled || !input_changes) return 21;
    HMODULE cvar_module = LoadLibraryW(argv[3]);
    if (!cvar_module) return 29;
    auto set_mode = reinterpret_cast<void (__cdecl*)(int)>(GetProcAddress(cvar_module, "FakeSetMode"));
    auto dispatches = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(cvar_module, "FakeDispatches"));
    auto arguments_valid = reinterpret_cast<bool (__cdecl*)()>(GetProcAddress(cvar_module, "FakeArgumentsValid"));
    auto dispatch_thread = reinterpret_cast<DWORD (__cdecl*)()>(GetProcAddress(cvar_module, "FakeDispatchThread"));
    if (!set_mode || !dispatches || !arguments_valid || !dispatch_thread) return 30;
    wchar_t temp[MAX_PATH]{};
    if (!GetTempPathW(MAX_PATH, temp)) return 2;
    const auto test_directory = std::filesystem::path(temp) /
        (L"LobbyScreeningD3D-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    const auto plugin_directory = test_directory / L"neko" / L"plugins";
    const auto local_appdata = test_directory / L"localappdata";
    std::filesystem::create_directories(plugin_directory);
    std::filesystem::create_directories(local_appdata);
    const auto config_directory = plugin_directory / L"LobbyScreening" / L"user" / L"screening";
    const auto local_directory = plugin_directory / L"LobbyScreening" / L"local";
    const auto log_directory = plugin_directory / L"LobbyScreening" / L"log";
    const auto alpha_path = config_directory / L"Alpha.json";
    const auto beta_path = config_directory / L"Beta.json";
    const auto last_path = config_directory / L"last.json";
    lobbyscreening::MatchProfile matching_conditions;
    lobbyscreening::FilterConfig channel_conditions;
    if (matching_test) {
        auto& search = matching_conditions.search;
        search.difficulty = "hard";
        search.state = "lobby";
        search.distance = 3; search.result_limit = 37; search.available_slots = 2;
        search.string_filters = {{true, "match_only", "yes", 0}, {false, "disabled_match", "no", 0}};
        search.numerical_filters = {{true, "match_number", 8, -2}, {false, "disabled_match_number", 999, 0}};
        search.use_near = true; search.near_key = "match_rank"; search.near_value = 42;
        channel_conditions.search.mode = "versus";
        channel_conditions.search.distance = 0; channel_conditions.search.result_limit = 11; channel_conditions.search.available_slots = 3;
        channel_conditions.search.string_filters = {{true, "channel_only", "yes", 0}};
        std::string error;
        if (!lobbyscreening::save_match_profile(plugin_directory / L"LobbyScreening" / L"user" / L"matching" / L"last.json", matching_conditions, error) ||
            !lobbyscreening::save_filter_config(last_path, channel_conditions, error)) return 178;
    }
    if (profile_test) {
        lobbyscreening::FilterConfig alpha, beta;
        beta.display.campaign_filter = lobbyscreening::CampaignFilter::Addon;
        std::string error;
        if (!lobbyscreening::save_filter_config(alpha_path, alpha, error) ||
            !lobbyscreening::save_filter_config(beta_path, beta, error) ||
            !lobbyscreening::save_filter_config(last_path, alpha, error, "Alpha.json", true)) return 54;
    }
    if (hotkey_restart_test) {
        lobbyscreening::AppSettings custom;
        custom.hotkey = {VK_F8, true, false, false};
        custom.show_debug = true;
        if (!lobbyscreening::save_app_settings(local_directory / L"settings.json", custom)) return 90;
    }
    if(background_test) {
        lobbyscreening::ThemeConfig theme;theme.colors["WindowBg"]={.1f,.1f,.1f,.35f};
        std::string error;
        if(!lobbyscreening::save_theme(local_directory/L"theme.json",theme,error))return 540;
    }
    if(group_test || hosting_test) {
        lobbyscreening::AppSettings paged; paged.list_page_size=3;
        if(!lobbyscreening::save_app_settings(local_directory/L"settings.json",paged)) return 206;
    }
    if(history_test) {
        std::map<std::uint64_t,lobbyscreening::GroupServer> old_history;
        for(int i=0;i<2;++i) {
            lobbyscreening::GroupServer server; server.ip=0x7f000060+i; server.port=27015; server.query_port=27016;
            server.name=i==0?"Earlier visit":"Later visit";
            server.played_at=i==0?"2026-01-01T00:00:00Z":"2026-01-02T00:00:00Z";
            server.sources=lobbyscreening::server_source_bit(lobbyscreening::ServerSource::History);
            old_history.emplace(server.key(),std::move(server));
        }
        std::string error;
        if(!lobbyscreening::save_group_servers(local_directory/L"servers.sqlite3",old_history,error)) return 299;
    }
    if (maximize_test) {
        const lobbyscreening::WindowGeometry geometry{180, 90, 1000, 620, false};
        if (!lobbyscreening::save_window_geometry(local_directory / L"window.json", geometry)) return 121;
    }
    if (!SetEnvironmentVariableW(L"LOCALAPPDATA", local_appdata.c_str())) return 3;
    const auto plugin_path = plugin_directory / L"LobbyScreening.dll";
    std::filesystem::copy_file(argv[1], plugin_path);
    HINSTANCE instance = GetModuleHandleW(nullptr);
    HWND window = nullptr;
    if (ansi_window) {
        WNDCLASSA window_class{};
        window_class.lpfnWndProc = test_ansi_window_proc;
        window_class.hInstance = instance;
        window_class.lpszClassName = "LobbyScreeningAnsiTestWindow";
        if (!RegisterClassA(&window_class)) return 4;
        window = CreateWindowA(window_class.lpszClassName, "LobbyScreening offline test", WS_OVERLAPPEDWINDOW,
                               0, 0, 1296, 759, nullptr, nullptr, instance, nullptr);
    } else {
        WNDCLASSW window_class{};
        window_class.lpfnWndProc = test_window_proc;
        window_class.hInstance = instance;
        window_class.lpszClassName = L"LobbyScreeningTestWindow";
        if (!RegisterClassW(&window_class)) return 4;
        window = CreateWindowW(window_class.lpszClassName, L"LobbyScreening offline test", WS_OVERLAPPEDWINDOW,
                               0, 0, argc >= 5 && !compact_preview ? 1296 : 640, argc >= 5 && !compact_preview ? 759 : 480, nullptr, nullptr, instance, nullptr);
    }
    if (!window) return 5;
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) return 77;
    D3DPRESENT_PARAMETERS parameters{};
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_COPY;
    parameters.hDeviceWindow = window;
    parameters.BackBufferWidth = argc >= 5 && !compact_preview ? 1280 : 640;
    parameters.BackBufferHeight = argc >= 5 && !compact_preview ? 720 : 480;
    parameters.BackBufferFormat = D3DFMT_UNKNOWN;
    IDirect3DDevice9* device = nullptr;
    if (FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
                                 D3DCREATE_SOFTWARE_VERTEXPROCESSING, &parameters, &device))) return 77;
    HMODULE module = LoadLibraryW(plugin_path.c_str());
    if (!module) return 6;
    using Factory = IL4NPlugin* (__cdecl*)();
    auto factory = reinterpret_cast<Factory>(GetProcAddress(module, "GetL4NPluginInstance"));
    if (!factory) return 7;
    factory()->OnD3DDeviceCreated(device, false);
    if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 8;
    BYTE keys[256]{};
    BYTE saved[256]{};
    GetKeyboardState(saved);
    std::copy(std::begin(saved), std::end(saved), std::begin(keys));
    keys[VK_SHIFT] = hotkey_restart_test ? 0 : 0x80;
    keys[VK_CONTROL] = hotkey_restart_test ? 0x80 : 0;
    const auto toggle = [&]() {
        SetKeyboardState(keys);
        const WPARAM key = hotkey_restart_test ? VK_F8 : VK_F10;
        SendMessageW(window, WM_KEYDOWN, key, 1);
        SetKeyboardState(saved);
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return false;
        SendMessageW(window, WM_KEYUP, key, 0);
        return SUCCEEDED(device->Present(nullptr, nullptr, nullptr, nullptr));
    };
    const auto pump = [&]() {
        MSG message{};
        while (PeekMessageW(&message, window, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
    };
    const auto click = [&](int x_position, int y_position) {
        const LPARAM position = MAKELPARAM(x_position, y_position);
        SendMessageW(window, WM_MOUSEMOVE, 0, position);
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return false;
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, position);
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return false;
        SendMessageW(window, WM_LBUTTONUP, 0, position);
        // Render once after the release has activated the widget. Background
        // controllers run at the start of a frame, rather than twice per frame.
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return false;
        return SUCCEEDED(device->Present(nullptr, nullptr, nullptr, nullptr));
    };
    const auto fail_view=[&](int code) {
        std::vector<std::uint32_t> pixels; UINT width=0,height=0;
        if(capture_pixels(device,pixels,width,height)) save_capture(L"d3d-ui-failure-"+std::to_wstring(code)+L".bmp",pixels,width,height);
        std::fprintf(stderr,"D3D UI check failed: %d\n",code); return code;
    };
    // The DLL and test host link separate core state. Flush through the normal
    // Windows end-session checkpoint before inspecting files from the host.
    // Timing and coalescing are tested independently with a fake clock and a
    // real background worker in storage_tests.
    const auto checkpoint_load_filter_config=[&](auto&&... args) {
        SendMessageW(window,WM_QUERYENDSESSION,0,0);
        return lobbyscreening::load_filter_config(std::forward<decltype(args)>(args)...);
    };
    const auto checkpoint_load_match_profile=[&](auto&&... args) {
        SendMessageW(window,WM_QUERYENDSESSION,0,0);
        return lobbyscreening::load_match_profile(std::forward<decltype(args)>(args)...);
    };
    const auto checkpoint_load_host_profile=[&](auto&&... args) {
        SendMessageW(window,WM_QUERYENDSESSION,0,0);
        return lobbyscreening::load_host_profile(std::forward<decltype(args)>(args)...);
    };
    const auto checkpoint_load_app_settings=[&](auto&&... args) {
        SendMessageW(window,WM_QUERYENDSESSION,0,0);
        return lobbyscreening::load_app_settings(std::forward<decltype(args)>(args)...);
    };
    const auto checkpoint_load_window_geometry=[&](auto&&... args) {
        SendMessageW(window,WM_QUERYENDSESSION,0,0);
        return lobbyscreening::load_window_geometry(std::forward<decltype(args)>(args)...);
    };
    const auto checkpoint_load_group_servers=[&](auto&&... args) {
        SendMessageW(window,WM_QUERYENDSESSION,0,0);
        return lobbyscreening::load_group_servers(std::forward<decltype(args)>(args)...);
    };
    const auto checkpoint_load_group_filters=[&](auto&&... args) {
        SendMessageW(window,WM_QUERYENDSESSION,0,0);
        return lobbyscreening::load_group_filters(std::forward<decltype(args)>(args)...);
    };
    if (!toggle()) return fail_view(9);
    if (dispatches() != 0 || !input_enabled() || input_changes() != 0) return fail_view(22);
    pump();
    if (dispatches() != 1 || !arguments_valid() || dispatch_thread() != GetCurrentThreadId()) return fail_view(31);
    if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(32);
    if(background_test) {
        using namespace lobbyscreening;
        const auto steam=LoadLibraryW(argv[5]);if(!steam)return fail_view(540);
        const auto control=reinterpret_cast<void(__cdecl*)(int,std::uint64_t)>(GetProcAddress(module,"ChannelFixtureControl"));
        const auto inspect=reinterpret_cast<std::uint64_t(__cdecl*)(int)>(GetProcAddress(module,"ChannelFixtureInspect"));
        const auto rect=reinterpret_cast<float(__cdecl*)(const char*,int)>(GetProcAddress(module,"ChannelFixtureRect"));
        const auto reveal=reinterpret_cast<void(__cdecl*)(const char*)>(GetProcAddress(module,"ChannelFixtureReveal"));
        const auto host_control=reinterpret_cast<void(__cdecl*)(int)>(GetProcAddress(module,"HostingFixtureControl"));
        const auto steam_pump=reinterpret_cast<void(__cdecl*)()>(GetProcAddress(steam,"FakeSteamPump"));
        const auto owner=reinterpret_cast<void(__cdecl*)(bool)>(GetProcAddress(steam,"FakeSteamOtherOwner"));
        const auto scenario=reinterpret_cast<void(__cdecl*)(int)>(GetProcAddress(steam,"FakeSteamSetScenario"));
        const auto reply=reinterpret_cast<void(__cdecl*)(int)>(GetProcAddress(steam,"FakeSteamLabAutoReply"));
        const auto joins=reinterpret_cast<int(__cdecl*)()>(GetProcAddress(steam,"FakeSteamJoinCalls"));
        const auto joined=reinterpret_cast<std::uint64_t(__cdecl*)()>(GetProcAddress(steam,"FakeSteamLabJoinedLobby"));
        fixture_room=reinterpret_cast<void(__cdecl*)(bool,bool)>(GetProcAddress(steam,"FakeSteamNativeRoom"));
        if(!control||!inspect||!rect||!reveal||!host_control||!steam_pump||!owner||!scenario||!reply||!joins||!joined||!fixture_room)return fail_view(541);
        const auto frames=[&](int count){for(int i=0;i<count;++i){pump();steam_pump();if(FAILED(device->Present(nullptr,nullptr,nullptr,nullptr)))return false;Sleep(15);}return true;};
        const auto until=[&](auto ready,int count=180){for(int i=0;i<count;++i){if(!frames(1))return false;if(ready())return true;}return false;};
        const auto at=[&](const char* name){reveal(name);return frames(3)&&click(static_cast<int>(rect(name,0)+rect(name,2)/2),static_cast<int>(rect(name,1)+rect(name,3)/2));};
        const auto close_window=[&](const char* name){return click(static_cast<int>(rect(name,0)+rect(name,2)-10),static_cast<int>(rect(name,1)+10));};
        HostingFixtureDisconnect();owner(true);scenario(1);reply(0);
        if(inspect(42)||inspect(43))return fail_view(542);
        control(10,0);if(!until([&]{return inspect(12)!=0;}))return fail_view(543);
        host_control(31);if(!frames(1)||!inspect(52))return fail_view(543);
        const auto before_close=joins();
        if(!close_window("main_window")||!frames(170)||inspect(3)||inspect(8)||inspect(18)||inspect(22)||inspect(45)||inspect(52)||joined()||joins()!=before_close)return fail_view(544);
        const auto stopped_samples=fixture_samples;
        if(!frames(12)||fixture_samples!=stopped_samples||!toggle()||!frames(8)||joins()!=before_close)return fail_view(545);
        // Real settings controls enforce the parent/child relationship and save.
        control(24,0);if(!frames(3)||!at("background_compact")||inspect(43))return fail_view(546);
        if(!at("background_running")||!at("background_compact")||!at("settings_close")||!frames(3))return fail_view(547);
        AppSettings settings;
        if(!checkpoint_load_app_settings(local_directory/L"settings.json",settings)||!settings.background_running||!settings.background_compact)return fail_view(548);
        control(26,0);control(20,0);
        if(!until([&]{return inspect(12)!=0;})||!toggle()||!frames(8)||!inspect(44)||!inspect(18)||inspect(3)||inspect(8))return fail_view(549);
        if(inspect(47)||!(inspect(46)&(1u<<9))||inspect(48)!=55||inspect(49)!=75||
           inspect(50)!=350||std::abs(static_cast<int>(inspect(51))-89)>1)return fail_view(550);
        const auto mouse_before=forwarded_mouse_down;
        if(!click(70,90)||forwarded_mouse_down!=mouse_before+1)return fail_view(551);
        device->Clear(0,nullptr,D3DCLEAR_TARGET,D3DCOLOR_XRGB(20,20,24),1,0);device->Present(nullptr,nullptr,nullptr,nullptr);
        {std::vector<std::uint32_t> px;UINT w=0,h=0;if(!capture_pixels(device,px,w,h)||!save_capture(L"background-ui-preview.bmp",px,w,h))return fail_view(552);}
        // Main sheet, its popup, and a separate log window all outrank the HUD.
        if(!toggle()||!frames(3)||inspect(44))return fail_view(553);
        control(24,0);if(!frames(3)||inspect(44)||!at("settings_close"))return fail_view(553);
        control(21,0);if(!toggle()||!frames(3)||!inspect(44))return fail_view(554);
        control(27,0);if(!frames(3)||inspect(44)||!inspect(33))return fail_view(555);
        control(28,0);if(!frames(3)||!inspect(44))return fail_view(555);
        reply(3);if(!until([&]{return inspect(10)==4&&!inspect(53);},320)){control(30,0);return fail_view(556);}
        control(11,0);control(12,0);
        if(!frames(5)||!inspect(44))return fail_view(556); // Enabled HUD also shows idle status.
        // Task-driven compacting stays foreground work even with background off.
        if(!toggle()||!frames(3))return fail_view(557);
        control(25,0);control(1,1001);
        if(!frames(6)||!inspect(2)||!inspect(8)||inspect(44))return fail_view(558);
        const auto disconnect_before=fixture_disconnects;
        if(!close_window("task_window")||!frames(6)||inspect(2)||inspect(8)||inspect(44)||fixture_disconnects!=disconnect_before)return fail_view(559);
        // With background allowed, closing the compact sheet keeps its task;
        // disabling background while hidden must stop it immediately.
        if(!toggle()||!frames(3))return fail_view(560);
        control(25,2);control(1,1002);
        if(!frames(5)||inspect(44)||!close_window("task_window")||!frames(5)||!inspect(2)||!inspect(44))return fail_view(561);
        control(25,0);if(!frames(5)||inspect(2)||inspect(44)||inspect(18))return fail_view(562);
        // Closing a host task stops automation but restores its temporary
        // native server override once, without disconnecting the game.
        const auto host_inspect=reinterpret_cast<unsigned(__cdecl*)()>(GetProcAddress(module,"HostingFixtureInspect"));
        if(!host_inspect||!toggle()||!frames(5))return fail_view(563);
        host_control(1);if(!until([&]{return inspect(54)!=0;}))return fail_view(563);
        host_control(2);if(!frames(8)||!(host_inspect()&16))return fail_view(563);
        const auto restores_before=fixture_restores,disconnects_before=fixture_disconnects;
        if(!close_window("main_window")||!frames(10)||(host_inspect()&16)||
           fixture_restores!=restores_before+1||fixture_disconnects!=disconnects_before)return fail_view(564);
        device->Release();d3d->Release();DestroyWindow(window);
        std::error_code cleanup;std::filesystem::remove_all(test_directory,cleanup);return 0;
    }
    if(history_test) {
        HMODULE steam=LoadLibraryW(argv[5]); if(!steam) return fail_view(300);
        auto servers_pump=reinterpret_cast<void(__cdecl*)()>(GetProcAddress(steam,"FakeServersPump"));
        auto pings=reinterpret_cast<int(__cdecl*)(std::uint32_t,std::uint16_t)>(GetProcAddress(steam,"FakeServersPingRequests"));
        auto inspect_browser=reinterpret_cast<std::uint64_t(__cdecl*)(int)>(GetProcAddress(module,"ServerBrowserFixtureInspect"));
        if(!servers_pump || !pings || !inspect_browser) return fail_view(300);
        const auto frames=[&](int count) {
            for(int i=0;i<count;++i) { pump(); servers_pump(); if(FAILED(device->Present(nullptr,nullptr,nullptr,nullptr))) return false; Sleep(25); }
            return true;
        };
        fixture_game={}; fixture_game.available=true; fixture_game.signon=1;
        fixture_game.identity={1234,100,{0x7f000032,27015}}; fixture_packets=false;
        if(!frames(16) || !click(35,132) || !frames(6)) return fail_view(301);
        std::map<std::uint64_t,lobbyscreening::GroupServer> servers; std::string error;
        const auto current=(0x7f000032ULL<<16)|27015;
        const auto manual=(0x7f000033ULL<<16)|27015;
        const auto earliest=(0x7f000060ULL<<16)|27015;
        if(!checkpoint_load_group_servers(local_directory/L"servers.sqlite3",servers,error) || servers.size()!=3 ||
           servers.at(current).played_at.empty() || pings(0x7f000032,27015)!=1 || fixture_game.signon!=1 || !fixture_game.map.empty()) return fail_view(302);
        const auto visited_at=servers.at(current).played_at;
        fixture_game.signon=6; fixture_game.identity.native_lobby=123;
        if(!frames(12) || pings(0x7f000032,27015)!=1) return fail_view(303);
        // The real input widget accepts an address and immediately bookmarks it.
        if(!click(277,117) || !frames(2) || !click(360,80)) return fail_view(304);
        for(wchar_t c:std::wstring(L"127.0.0.51:27015")) SendMessageW(window,WM_CHAR,c,0);
        if(!click(515,80)) return fail_view(305);
        if(!frames(16) || !checkpoint_load_group_servers(local_directory/L"servers.sqlite3",servers,error) ||
           servers.size()!=4 || !servers.count(manual) || !servers.at(manual).favorite || pings(0x7f000033,27015)!=1) return fail_view(305);
        if(!click(360,80)) return fail_view(306);
        for(wchar_t c:std::wstring(L"127.0.0.51:99999")) SendMessageW(window,WM_CHAR,c,0);
        SendMessageW(window,WM_KEYDOWN,VK_RETURN,1); device->Present(nullptr,nullptr,nullptr,nullptr);
        SendMessageW(window,WM_KEYUP,VK_RETURN,0);
        if(!frames(4) || !checkpoint_load_group_servers(local_directory/L"servers.sqlite3",servers,error) || servers.size()!=4) return fail_view(306);
        if(!click(220,117) || !frames(4) || inspect_browser(0)!=2 ||
           inspect_browser(1)!=static_cast<std::uint64_t>(lobbyscreening::ServerSortColumn::Played) || !inspect_browser(2) ||
           inspect_browser(3)!=current || inspect_browser(4)!=0) return fail_view(307);
        if(!click(335,80) || !click(315,112) || !frames(4) || inspect_browser(2) || inspect_browser(3)!=earliest) return fail_view(308);
        if(!click(220,117) || !frames(3) || !inspect_browser(2) || inspect_browser(3)!=current) return fail_view(313);
        if(!click(120,117) || !click(220,117) || !frames(4) || !inspect_browser(2) || inspect_browser(3)!=current) return fail_view(309);
        if(!click(300,133) || !frames(3) || inspect_browser(1)==static_cast<std::uint64_t>(lobbyscreening::ServerSortColumn::Played)) return fail_view(310);
        if(!click(335,80) || !click(315,96) || !frames(4) || !inspect_browser(2) || inspect_browser(3)!=current) return fail_view(311);
        if(!checkpoint_load_group_servers(local_directory/L"servers.sqlite3",servers,error) || servers.at(current).played_at!=visited_at || pings(0x7f000032,27015)!=1) return fail_view(312);
        device->Release(); d3d->Release(); DestroyWindow(window);
        std::error_code cleanup; std::filesystem::remove_all(test_directory,cleanup);
        return 0;
    }
    if(channel_pipeline_test){
        using namespace lobbyscreening;
        const auto steam=LoadLibraryW(argv[5]);if(!steam)return fail_view(480);
        const auto control=reinterpret_cast<void(__cdecl*)(int,std::uint64_t)>(GetProcAddress(module,"ChannelFixtureControl"));
        const auto inspect=reinterpret_cast<std::uint64_t(__cdecl*)(int)>(GetProcAddress(module,"ChannelFixtureInspect"));
        const auto rect=reinterpret_cast<float(__cdecl*)(const char*,int)>(GetProcAddress(module,"ChannelFixtureRect"));
        const auto reveal=reinterpret_cast<void(__cdecl*)(const char*)>(GetProcAddress(module,"ChannelFixtureReveal"));
        const auto data_response=reinterpret_cast<void(__cdecl*)(int)>(GetProcAddress(steam,"FakeSteamDataResponse"));
        const auto joins=reinterpret_cast<int(__cdecl*)()>(GetProcAddress(steam,"FakeSteamJoinCalls"));
        const auto joined=reinterpret_cast<std::uint64_t(__cdecl*)()>(GetProcAddress(steam,"FakeSteamLabJoinedLobby"));
        const auto data_reads=reinterpret_cast<int(__cdecl*)(int)>(GetProcAddress(steam,"FakeSteamLabReadCount"));
        const auto join_response=reinterpret_cast<void(__cdecl*)(unsigned int)>(GetProcAddress(steam,"FakeSteamJoinResponse"));
        const auto drop_replies=reinterpret_cast<void(__cdecl*)(int)>(GetProcAddress(steam,"FakeSteamLabDropReplies"));
        const auto pump_steam=reinterpret_cast<void(__cdecl*)()>(GetProcAddress(steam,"FakeSteamPump"));
        const auto owner=reinterpret_cast<void(__cdecl*)(bool)>(GetProcAddress(steam,"FakeSteamOtherOwner"));
        const auto reply=reinterpret_cast<void(__cdecl*)(int)>(GetProcAddress(steam,"FakeSteamLabAutoReply"));
        const auto scenario=reinterpret_cast<void(__cdecl*)(int)>(GetProcAddress(steam,"FakeSteamSetScenario"));
        const auto chat=reinterpret_cast<void(__cdecl*)(std::uint64_t,std::uint64_t,const void*,int)>(GetProcAddress(steam,"FakeSteamLabChat"));
        fixture_room=reinterpret_cast<void(__cdecl*)(bool,bool)>(GetProcAddress(steam,"FakeSteamNativeRoom"));
        if(!control||!inspect||!rect||!reveal||!data_response||!joins||!joined||!data_reads||!join_response||!drop_replies||!pump_steam||!owner||!reply||!scenario||!chat||!fixture_room)return fail_view(481);
        const auto frames=[&](int count){for(int i=0;i<count;++i){pump();pump_steam();if(FAILED(device->Present(nullptr,nullptr,nullptr,nullptr)))return false;Sleep(15);}return true;};
        const auto until=[&](auto ready,int count=160){for(int i=0;i<count;++i){if(!frames(1))return false;if(ready())return true;}return false;};
        const auto phase=[&](EntryPhase p){return inspect(0)==static_cast<unsigned>(p);};
        const auto capture=[&](const wchar_t* name){std::vector<std::uint32_t> px;UINT w=0,h=0;return capture_pixels(device,px,w,h)&&save_capture(name,px,w,h);};
        const auto at=[&](const char* name){reveal(name);return frames(3) && click(static_cast<int>(rect(name,0)+rect(name,2)/2),static_cast<int>(rect(name,1)+rect(name,3)/2));};
        HostingFixtureDisconnect();scenario(1);owner(true);reply(0);control(10,0);
        if(!until([&]{return inspect(14)==4 && inspect(12);}) || inspect(13) || inspect(11)!=4)return fail_view(482);
        if(std::abs(rect("stop_search",3)-rect("stop_fetch",3))>1 || !rect("fetch_spinner",2) ||
           rect("keyword",0)+rect("keyword",2)>rect("stop_search",0) || std::abs(rect("keyword",1)-rect("stop_search",1))>1)return fail_view(498);
        control(11,0);if(!frames(3) || !inspect(12) || !inspect(18))return fail_view(483);
        const auto before_resume=joins();
        if(!at("stop_fetch") || !frames(3) || inspect(18) || !rect("resume_fetch",2))return fail_view(503);
        if(!at("resume_fetch") || !frames(4) || !inspect(18) || !inspect(22) || joins()!=before_resume+1)return fail_view(504);
        // First candidate is 1001, and the remaining three use automatic replies.
        reply(3);const auto packet=lab_fixtures::reply_with_members();chat(1001,76561198000000001ULL,packet.data(),static_cast<int>(packet.size()));
        if(!until([&]{return inspect(10)==4 && !inspect(12);}) || inspect(13))return fail_view(484);
        control(13,0);if(!frames(3)||inspect(13)!=4)return fail_view(485);
        control(14,0);if(!frames(3)||inspect(13))return fail_view(486);
        control(15,0);control(18,0);if(!frames(3)||inspect(13)!=4)return fail_view(487);
        if(!click(static_cast<int>(rect("first_row",0)+rect("first_row",2)/2),static_cast<int>(rect("first_row",1)+rect("first_row",3)/2)) ||
           !frames(3) || inspect(20)!=3 || inspect(21)!=3 || !rect("server_members",3) || !rect("server_fields",3))return fail_view(499);
        const auto remembered_selected=inspect(17);
        // Exercise both real search buttons: existing selection, IP/member
        // snapshots and visible rows survive while fresh replies are pending.
        for(const char* action:{"search","continuous_search"}) {
            const auto remembered_revision=inspect(24);
            const auto remembered_joins=joins();reply(0);
            if(!at(action) || !frames(6) || inspect(17)!=remembered_selected || inspect(24)!=remembered_revision ||
               inspect(10)!=4 || inspect(11)!=4 || inspect(13)!=4 || inspect(20)!=3 || joins()!=remembered_joins+1)
                return fail_view(513);
            if(!at("stop_search") || !frames(4))return fail_view(514);
            reply(3);chat(1001,76561198000000001ULL,packet.data(),static_cast<int>(packet.size()));
            if(!until([&]{return !inspect(12);}) || inspect(10)!=4 || inspect(13)!=4 ||
               inspect(17)!=remembered_selected || joins()!=remembered_joins+4)return fail_view(515);
        }
        const auto before_metadata_joins=joins(),before_metadata_reads=data_reads(0);
        const auto observations=inspect(25);data_response(1);
        if(!at("refresh_lobby") || !until([&]{return !inspect(23);}) || data_reads(0)!=before_metadata_reads+1 ||
           joins()!=before_metadata_joins || inspect(25)!=observations || inspect(13)!=4)return fail_view(505);
        const auto server_revision=inspect(24);
        if(!at("refresh_server") || !until([&]{return inspect(24)>server_revision && !inspect(12);}) ||
           inspect(10)!=4 || inspect(11)!=4 || inspect(20)!=3 || joins()!=before_metadata_joins+1)return fail_view(506);
        const auto selected_before_failure=inspect(17);
        // An accepted ReplyJoinData without IP:port is still cached, but the
        // hide-without-server option must not display it as a server lobby.
        const auto before_no_address=inspect(24);reply(0);
        if(!at("refresh_server") || !until([&]{return joined()==selected_before_failure;}))return fail_view(521);
        const auto no_address=lab_fixtures::waiting_reply();
        chat(selected_before_failure,76561198000000001ULL,no_address.data(),static_cast<int>(no_address.size()));
        if(!until([&]{return inspect(24)>before_no_address && !inspect(12);}) || !frames(3) ||
           inspect(13)!=3 || inspect(10)!=4 || inspect(17)!=selected_before_failure || !inspect(27) || inspect(26))return fail_view(522);
        if(!at("hide_without_data") || !frames(3) || inspect(13)!=4 || inspect(27))return fail_view(523);
        if(!at("hide_without_data") || !frames(3) || inspect(13)!=3 || !inspect(27))return fail_view(524);
        reply(3);const auto before_address_recovery=inspect(24);
        if(!at("refresh_server") || !until([&]{return inspect(24)>before_address_recovery && !inspect(12);}) ||
           !frames(3) || inspect(13)!=4 || inspect(27) || inspect(20)!=3)return fail_view(525);
        // The hide-without-data option remains enabled: neither an admission
        // failure nor a rejected refresh may erase its last accepted snapshot.
        // Its row is hidden until recovery while its selected details remain.
        for(bool enter_failure:{false,true}) {
            const auto before_failed_revision=inspect(24);
            if(enter_failure)join_response(4);else reply(2);
            if(!at("refresh_server") || !until([&]{return inspect(24)>before_failed_revision && !inspect(12);}) ||
               !frames(4) || inspect(13)!=3 || inspect(10)!=4 || inspect(20)!=3 || inspect(17)!=selected_before_failure || !inspect(27) ||
               !rect("server_refresh_error",3))return fail_view(508);
            if(!at("hide_without_data") || !frames(3) || inspect(13)!=4 || inspect(29)!=1 || inspect(27))return fail_view(526);
            if(!at("hide_without_data") || !frames(3) || inspect(13)!=3 || !inspect(27))return fail_view(527);
            join_response(1);reply(3);
        }
        const auto before_recovered_revision=inspect(24);
        drop_replies(1);
        if(!at("refresh_server") || !until([&]{return inspect(24)>before_recovered_revision && !inspect(12);}) ||
           inspect(13)!=4 || inspect(10)!=4 || inspect(17)!=selected_before_failure || inspect(26))return fail_view(509);
        // Reproduce the real game: a successful IP lookup hits an enabled
        // exclusion rule. Hide its row but keep the selected details and explain.
        control(14,0);
        if(!frames(4) || inspect(13)!=0 || inspect(17)!=selected_before_failure || !inspect(27) ||
           inspect(20)!=3 || !rect("selected_hidden_reason",3))return fail_view(510);
        const auto hidden_revision=inspect(24);
        if(!at("refresh_server") || !until([&]{return inspect(24)>hidden_revision && !inspect(12);}) ||
           inspect(13)!=0 || inspect(17)!=selected_before_failure || inspect(20)!=3 || !inspect(28))return fail_view(511);
        control(13,0);if(!frames(4) || inspect(13)!=4 || inspect(27) || inspect(17)!=selected_before_failure)return fail_view(512);
        control(15,0);control(18,0);if(!frames(4))return fail_view(512);
        if(!capture(L"channel-v13-preview.bmp"))return fail_view(488);
        control(16,0);if(!frames(4)||!capture(L"channel-v13-minimum.bmp"))return fail_view(489);
        if(rect("refresh_lobby",0)<0 || rect("refresh_server",0)+rect("refresh_server",2)>918 ||
           rect("join_game",0)+rect("join_game",2)>918 || rect("join_game",1)+rect("join_game",3)>rect("server_address",1))return fail_view(507);
        control(17,0);if(!frames(3))return fail_view(490);
        // The frozen ReplyJoinData address must reject a different connection
        // port, even though the native lobby and IP are correct.
        control(1,1001);if(!until([&]{return fixture_channel_target==1001;})||inspect(3)||!inspect(8)||inspect(15)!=0xc6336408||inspect(16)!=27015)return fail_view(491);
        fixture_game.native_session=1234;fixture_game.native_state=7;fixture_game.native_game_started=true;
        fixture_game.identity={9991,100,{0xc6336408,27016},1001};fixture_game.signon=2;fixture_game.map.clear();fixture_packets=true;
        const auto before=fixture_disconnects;
        if(!until([&]{return fixture_disconnects>before && !inspect(2);})||!inspect(3)||inspect(8))return fail_view(492);
        // With the same endpoint, loading and playing are allowed. Missing
        // quality metrics do not prevent the one-shot ten-second close.
        if(!frames(8))return fail_view(493);control(1,1002);if(!until([&]{return fixture_channel_target==1002;}))return fail_view(493);
        fixture_game.native_session=1234;fixture_game.native_state=7;fixture_game.native_game_started=true;
        fixture_game.identity={9992,101,{0xc6336408,27015},1002};fixture_game.signon=2;fixture_game.map.clear();
        if(!frames(12)||!inspect(2)||inspect(3)||!inspect(8))return fail_view(494);
        fixture_game.signon=6;fixture_game.map="maps/c1m1_hotel.bsp";fixture_game.loss.reset();fixture_game.choke.reset();fixture_game.ping_ms=600.;
        if(!until([&]{return phase(EntryPhase::Quality);}) || !inspect(9) || !capture(L"channel-v13-compact.bmp"))return fail_view(495);
        if(!until([&]{return phase(EntryPhase::Complete);},800)||inspect(2)||inspect(8)||!fixture_game.identity.channel||fixture_disconnects!=before+1)return fail_view(496);
        if(!frames(20)||!phase(EntryPhase::Complete))return fail_view(497);
        // Restore through the actual button, including automatic memory. No
        // fetched data, typed rules, hidden flags or transient selection survive.
        HostingFixtureDisconnect();if(!toggle() || !frames(5))return fail_view(500);
        reply(0);control(10,0);if(!until([&]{return inspect(12);}))return fail_view(500);
        control(19,0);if(!frames(3))return fail_view(500);
        reveal("restore_defaults");if(!frames(3) || !click(static_cast<int>(rect("restore_defaults",0)+rect("restore_defaults",2)/2),
            static_cast<int>(rect("restore_defaults",1)+rect("restore_defaults",3)/2)) || !frames(4))return fail_view(501);
        FilterConfig restored;std::string restored_error,restored_source;
        if(!checkpoint_load_filter_config(last_path,restored,restored_error,&restored_source,true) ||
           !same_filter_config(restored,FilterConfig{}) || restored_source!="@builtin" || inspect(10) || inspect(11) ||
           inspect(13) || inspect(14) || inspect(18) || inspect(19)) {
            std::fprintf(stderr,"Restore check: source=%s default=%d received=%llu total=%llu rows=%llu candidates=%llu armed=%llu type=%llu button=(%.0f,%.0f,%.0f,%.0f) error=%s\n",
                restored_source.c_str(),same_filter_config(restored,FilterConfig{}),inspect(10),inspect(11),inspect(13),inspect(14),inspect(18),inspect(19),
                rect("restore_defaults",0),rect("restore_defaults",1),rect("restore_defaults",2),rect("restore_defaults",3),restored_error.c_str());
            return fail_view(502);
        }
        // With hiding disabled, every failed row uses the error text color
        // and exposes its reason in details. Automatic retry recovers them.
        owner(true);reply(2);data_response(1);control(20,0);
        if(!until([&]{return inspect(31)==4;}) || inspect(13)!=4 || inspect(29)!=4)return fail_view(516);
        control(11,0);
        if(!at("first_row") || !frames(3) || !rect("server_refresh_error",3) ||
           !capture(L"channel-v13-failed-rows.bmp"))return fail_view(517);
        reply(3);
        if(!until([&]{return inspect(10)==4 && !inspect(22);},350) || inspect(31) || inspect(29) ||
           inspect(26) || inspect(20)!=3)return fail_view(518);
        const auto before_invalid=joins();reply(2);data_response(0);control(20,0);
        if(!until([&]{return inspect(31)==4;}) || inspect(13)!=4)return fail_view(519);
        control(11,0);
        if(!until([&]{return !inspect(11) && !inspect(22);},350) || inspect(13) || joins()!=before_invalid+4)
            return fail_view(520);
        data_response(1);
        // Edit the real settings field, then verify persistence and live
        // application through the single-response cooldown scenario below.
        control(23,0);
        if(!frames(3))return fail_view(538);
        const auto edit_setting=[&](const char* name,wchar_t value) {
            if(!at(name))return false;
            BYTE keys[256]{};
            if(!GetKeyboardState(keys))return false;
            const BYTE old_control=keys[VK_CONTROL];
            keys[VK_CONTROL]=0x80;SetKeyboardState(keys);
            SendMessageW(window,WM_KEYDOWN,VK_CONTROL,1);
            SendMessageW(window,WM_KEYDOWN,'A',1);
            const bool ready=frames(1);
            SendMessageW(window,WM_KEYUP,'A',0);
            SendMessageW(window,WM_KEYUP,VK_CONTROL,0);
            keys[VK_CONTROL]=old_control;SetKeyboardState(keys);
            if(!ready || !frames(1))return false;
            SendMessageW(window,WM_CHAR,value,0);
            return frames(2);
        };
        if(!edit_setting("server_fetch_attempts",L'3') || !edit_setting("rate_limit_threshold",L'1') ||
           !at("settings_close") || !frames(3))return fail_view(538);
        AppSettings rate_settings;
        if(!checkpoint_load_app_settings(local_directory/L"settings.json",rate_settings) ||
           rate_settings.server_rate_limit_threshold!=1 || rate_settings.server_fetch_attempts!=3 ||
           inspect(41)!=3)return fail_view(539);
        control(21,0);if(!frames(4) || !rect("debug_log",2))return fail_view(528);
        join_response(15);control(20,0);
        if(!until([&]{return inspect(32)>0;}) || inspect(31) || inspect(29) || !rect("server_cooldown",3))return fail_view(529);
        const auto limited_joins=joins();
        if(!frames(20) || joins()!=limited_joins || !capture(L"channel-v13-rate-limit.bmp"))return fail_view(530);
        if(!at("debug_log"))return fail_view(531);
        if(!until([&]{return inspect(33);}) || FindWindowW(L"LobbyShield.DebugLog",nullptr))return fail_view(532);
        if(!capture(L"channel-v13-overlay-log.bmp"))return fail_view(533);
        // Closing the main sheet leaves an independent game overlay window,
        // including working title dragging and mouse capture outside the sheet.
        if(!toggle() || !frames(3) || inspect(3) || !inspect(33))return fail_view(535);
        // A real game clears its scene every frame; discard the old host frame
        // so the screenshot also proves the main sheet is no longer drawn.
        device->Clear(0,nullptr,D3DCLEAR_TARGET,D3DCOLOR_XRGB(20,20,24),1,0);
        device->Present(nullptr,nullptr,nullptr,nullptr);
        const auto old_x=inspect(34),old_y=inspect(35);
        const auto start=MAKELPARAM(old_x+100,old_y+10),moved=MAKELPARAM(old_x+145,old_y+35);
        // One frame per synthetic event, as with click(): pumping OS messages
        // between them would send MouseLeave for this hidden offline HWND.
        SendMessageW(window,WM_MOUSEMOVE,0,start);device->Present(nullptr,nullptr,nullptr,nullptr);
        SendMessageW(window,WM_LBUTTONDOWN,MK_LBUTTON,start);device->Present(nullptr,nullptr,nullptr,nullptr);
        SendMessageW(window,WM_MOUSEMOVE,MK_LBUTTON,moved);device->Present(nullptr,nullptr,nullptr,nullptr);
        SendMessageW(window,WM_LBUTTONUP,0,moved);device->Present(nullptr,nullptr,nullptr,nullptr);
        if(inspect(34)<=old_x+20 || inspect(35)<=old_y+10) {
            std::fprintf(stderr,"Log drag: (%llu,%llu) -> (%llu,%llu) main=%llu open=%llu\n",old_x,old_y,inspect(34),inspect(35),inspect(3),inspect(33));
            std::fprintf(stderr,"Mouse=%llu,%llu flags=%llu\n",inspect(38),inspect(39),inspect(40));
            return fail_view(536);
        }
        const auto forwarded=forwarded_mouse_down;
        if(!click(5,5) || forwarded_mouse_down!=forwarded+1)return fail_view(537);
        device->Clear(0,nullptr,D3DCLEAR_TARGET,D3DCOLOR_XRGB(20,20,24),1,0);
        device->Present(nullptr,nullptr,nullptr,nullptr);
        if(!capture(L"channel-v13-overlay-log-only.bmp"))return fail_view(533);
        control(22,0);if(!frames(3) || inspect(33))return fail_view(534);
        control(12,0);join_response(1);
        device->Release();d3d->Release();DestroyWindow(window);std::error_code cleanup;std::filesystem::remove_all(test_directory,cleanup);return 0;
    }
    if(channel_entry_test) {
        using namespace lobbyscreening;
        const auto steam=LoadLibraryW(argv[5]); if(!steam) return fail_view(380);
        fixture_room=reinterpret_cast<void (__cdecl*)(bool,bool)>(GetProcAddress(steam,"FakeSteamNativeRoom"));
        const auto control=reinterpret_cast<void (__cdecl*)(int,std::uint64_t)>(GetProcAddress(module,"ChannelFixtureControl"));
        const auto inspect=reinterpret_cast<std::uint64_t (__cdecl*)(int)>(GetProcAddress(module,"ChannelFixtureInspect"));
        const auto pump_steam=reinterpret_cast<void (__cdecl*)()>(GetProcAddress(steam,"FakeSteamPump"));
        const auto kick=reinterpret_cast<void (__cdecl*)()>(GetProcAddress(steam,"FakeSteamRoomKick"));
        if(!control || !inspect || !fixture_room || !pump_steam || !kick) return fail_view(381);
        const auto frames=[&](int count) {
            for(int frame=0;frame<count;++frame) { pump(); pump_steam(); if(FAILED(device->Present(nullptr,nullptr,nullptr,nullptr))) return false; Sleep(20); }
            return true;
        };
        const auto phase=[&](EntryPhase value) {return inspect(0)==static_cast<unsigned>(value);};
        const auto until=[&](auto ready,int limit=180) { for(int i=0;i<limit;++i) {if(!frames(1)) return false; if(ready()) return true;} return false; };
        const std::uint64_t first=109775241300000123ULL,second=first+1;
        const auto start=[&](std::uint64_t lobby) {
            const auto joins=fixture_channel_joins; control(1,lobby);
            return until([&]{return fixture_channel_joins>joins;},80) && phase(EntryPhase::Lobby) && !inspect(3) && inspect(8);
        };
        const auto waiting=[&](std::uint64_t lobby) {
            fixture_game.available=fixture_game.native_available=true; fixture_game.native_session=1234;
            fixture_game.identity.native_lobby=lobby; fixture_game.native_state=2; fixture_game.native_host=false;
            fixture_game.native_game_started=false; fixture_game.signon=0; fixture_game.identity.channel=0;
            fixture_game.background=fixture_game.loopback=false; fixture_game.native_gameplay=HostProfile{};
            return until([&]{return phase(EntryPhase::Map);},50);
        };
        const auto playing=[&](std::uint64_t lobby,bool metrics=true) {
            fixture_game.native_session=1234; fixture_game.native_state=7; fixture_game.native_game_started=true;
            fixture_game.identity.native_lobby=lobby; fixture_game.signon=6; fixture_game.identity.channel=9000;
            fixture_game.identity.created+=1.; fixture_game.identity.server={0x7f000064,27015};
            fixture_game.map="maps/c1m1_hotel.bsp"; fixture_game.ping_ms=30.;
            fixture_game.loss=metrics?std::optional<double>(.01):std::nullopt;
            fixture_game.choke=metrics?std::optional<double>(.01):std::nullopt;
            return until([&]{return phase(EntryPhase::Quality);},50);
        };
        HostingFixtureDisconnect(); if(!frames(12)) return fail_view(382); control(4,0);
        const auto capture=[&](const wchar_t* name) {
            std::vector<std::uint32_t> pixels; UINT width=0,height=0;
            return capture_pixels(device,pixels,width,height) && save_capture(name,pixels,width,height);
        };
        if(!click(1230,10) || !frames(3) || !inspect(5) || !capture(L"channel-help-preview.bmp")) return fail_view(407);
        const auto first_tip=inspect(6);
        if(!click(1230,10) || !frames(3) || inspect(6)==first_tip || !inspect(5)) return fail_view(408);
        if(!click(1080,222) || !frames(3) || inspect(5)) return fail_view(409);
        // All three stages stay open past the old timeout settings. No
        // countdown can finish monitoring; real absence disables both actions.
        for(int step=0;step<3;++step) {
            if(!start(first)) return fail_view(383+step);
            if(!frames(65) || !phase(EntryPhase::Lobby) || inspect(7)!=0 || inspect(3) || !inspect(8)) return fail_view(390+step);
            const auto before_disabled=fixture_channel_joins; control(3,0); control(2,0);
            if(!frames(5) || !phase(EntryPhase::Lobby) || fixture_channel_joins!=before_disabled || inspect(3) || !inspect(8)) return fail_view(393+step);
            if(!waiting(first) || inspect(7)!=3) return fail_view(386+step);
            if(step && (!frames(65) || !phase(EntryPhase::Map) || inspect(7)!=3 || inspect(3) || !inspect(8))) return fail_view(389);
            if(step==2 && (!playing(first,false) || !frames(65) || !phase(EntryPhase::Quality) || inspect(7)!=3 || inspect(3) || !inspect(8))) return fail_view(411);
            if(step==1) {
                // Explicit Leave disables repeated clicks immediately.
                control(2,0);
                if(inspect(7)!=0 || !until([&]{return phase(EntryPhase::Cancelled);}) || !inspect(3)) return fail_view(412);
            } else {
                // The player leaves in the game. No button may reconnect the
                // old target or send another disconnect after detection.
                HostingFixtureDisconnect();
                if(!until([&]{return phase(EntryPhase::Cancelled);}) || inspect(7)!=0 || !inspect(3)) return fail_view(413);
                const auto joins=fixture_channel_joins,disconnects=fixture_disconnects;
                control(3,0); control(2,0);
                if(!frames(5) || fixture_channel_joins!=joins || fixture_disconnects!=disconnects || inspect(3)!=1) return fail_view(414);
            }
        }
        // Same ID restarts, another ID replaces it, and old-target evidence is ignored.
        control(6,0); if(!start(first) || !waiting(first)) return fail_view(396);
        const auto old_disconnects=fixture_disconnects;
        if(!start(first) || fixture_disconnects<=old_disconnects || !waiting(first)) return fail_view(397);
        if(!capture(L"channel-entry-preview.bmp")) return fail_view(410);
        if(!start(second) || fixture_channel_target!=second) return fail_view(398);
        fixture_game.native_session=1234; fixture_game.identity.native_lobby=first; fixture_game.native_state=2;
        if(!frames(8) || !phase(EntryPhase::Lobby) || inspect(3) || !inspect(8)) return fail_view(399);
        if(!waiting(second)) return fail_view(400);
        const auto joins_before_skip=fixture_channel_joins,disconnects_before_skip=fixture_disconnects;
        control(3,0); if(!frames(5) || !phase(EntryPhase::Skipped) || inspect(3) ||
            fixture_channel_joins!=joins_before_skip || fixture_disconnects!=disconnects_before_skip) return fail_view(401);
        // Quality remains informational even when all metrics are healthy;
        // Skip preserves the current game connection and closes only the UI.
        // Further hidden membership monitoring now requires explicit opt-in.
        control(25,1);
        HostingFixtureDisconnect(); if(!frames(12)) return fail_view(402); control(4,0);
        if(!start(first) || !waiting(first) || !playing(first)) return fail_view(403);
        if(!frames(65) || !phase(EntryPhase::Quality) || inspect(3) || !inspect(8) || !fixture_game.identity.channel) return fail_view(404);
        const auto before_quality_skip=fixture_disconnects;
        control(3,0);
        if(!frames(5) || !phase(EntryPhase::Skipped) || inspect(3) || inspect(7)!=1 ||
            fixture_disconnects!=before_quality_skip || !fixture_game.identity.channel) return fail_view(415);
        HostingFixtureDisconnect();
        if(!until([&]{return phase(EntryPhase::Cancelled);}) || inspect(7)!=0) return fail_view(416);
        // Steam's explicit membership loss also disables actions after Skip,
        // even if native waiting-room fields have not caught up yet.
        if(!frames(12) || !start(first)) return fail_view(417);
        fixture_room(true,false);
        if(!waiting(first) || !frames(65)) return fail_view(417);
        control(3,0); if(!frames(5) || !phase(EntryPhase::Skipped) || inspect(7)!=1) return fail_view(418);
        kick();
        if(!until([&]{return phase(EntryPhase::Cancelled);}) || inspect(7)!=0) return fail_view(419);
        HostingFixtureDisconnect(); if(!frames(12)) return fail_view(405);
        const auto normal_joins=fixture_channel_joins; control(5,second);
        if(!frames(5) || inspect(3) || fixture_channel_joins!=normal_joins+1) return fail_view(406);
        device->Release(); d3d->Release(); DestroyWindow(window);
        std::error_code cleanup; std::filesystem::remove_all(test_directory,cleanup); return 0;
    }
    if(search_schedule_test) {
        const auto steam=LoadLibraryW(argv[5]); if(!steam) return fail_view(370);
        const auto control=reinterpret_cast<void (__cdecl*)(int)>(GetProcAddress(module,"HostingFixtureControl"));
        const auto lobby_requests=reinterpret_cast<int (__cdecl*)()>(GetProcAddress(steam,"FakeSteamRequests"));
        const auto server_requests=reinterpret_cast<int (__cdecl*)()>(GetProcAddress(steam,"FakeServersRequests"));
        const auto steam_pump=reinterpret_cast<void (__cdecl*)()>(GetProcAddress(steam,"FakeSteamPump"));
        const auto server_pump=reinterpret_cast<void (__cdecl*)()>(GetProcAddress(steam,"FakeServersPump"));
        if(!control || !lobby_requests || !server_requests || !steam_pump || !server_pump) return fail_view(371);
        const auto frames=[&](int count) {
            for(int frame=0;frame<count;++frame) {
                pump(); steam_pump(); server_pump();
                if(FAILED(device->Present(nullptr,nullptr,nullptr,nullptr))) return false;
                Sleep(20);
            }
            return true;
        };
        const auto channel_control=reinterpret_cast<void(__cdecl*)(int,std::uint64_t)>(GetProcAddress(module,"ChannelFixtureControl"));
        if(!channel_control)return fail_view(371);
        channel_control(25,1);control(10); if(!frames(8)) return fail_view(372);
        auto before=lobby_requests(); control(30);
        const auto lobby_start=GetTickCount64();
        if(!frames(8) || lobby_requests()<=before || GetTickCount64()-lobby_start>=1000) return fail_view(373);
        control(32); if(!frames(15)) return fail_view(374);
        before=server_requests(); control(31);
        const auto server_start=GetTickCount64();
        if(!frames(8) || server_requests()<=before || GetTickCount64()-server_start>=1000) return fail_view(375);
        control(32);
        device->Release(); d3d->Release(); DestroyWindow(window);
        std::error_code cleanup; std::filesystem::remove_all(test_directory,cleanup);
        return 0;
    }
    if (hosting_test) {
        HMODULE steam=LoadLibraryW(argv[5]); if(!steam) return fail_view(220);
        fixture_room=reinterpret_cast<void (__cdecl*)(bool,bool)>(GetProcAddress(steam,"FakeSteamNativeRoom"));
        auto steam_pump=reinterpret_cast<void (__cdecl*)()>(GetProcAddress(steam,"FakeSteamPump"));
        auto servers_pump=reinterpret_cast<void (__cdecl*)()>(GetProcAddress(steam,"FakeServersPump"));
        auto control=reinterpret_cast<void (__cdecl*)(int)>(GetProcAddress(module,"HostingFixtureControl"));
        auto inspect=reinterpret_cast<unsigned (__cdecl*)()>(GetProcAddress(module,"HostingFixtureInspect"));
        auto queue=reinterpret_cast<std::uint64_t (__cdecl*)(int)>(GetProcAddress(module,"HostingFixtureQueue"));
        if(!fixture_room || !steam_pump || !servers_pump || !control || !inspect || !queue) return fail_view(221);
        const auto frames=[&](int count) {
            for(int i=0;i<count;++i) { pump(); steam_pump(); servers_pump(); if(FAILED(device->Present(nullptr,nullptr,nullptr,nullptr))) return false; Sleep(20); }
            return true;
        };
        if(recovery_test) {
            using namespace lobbyscreening;
            const auto until=[&](auto ready,int limit=450) {
                for(int i=0;i<limit;++i) { if(!frames(1)) return false; if(ready()) return true; }
                return false;
            };
            const auto setup=[&](const char* type,bool finite) {
                if(inspect()&16) {
                    control(100+static_cast<int>(inspect()&1024?HostTaskAction::StopOnly:HostTaskAction::CancelSearch));
                    if(!until([&]{return !(inspect()&16);})) return false;
                }
                fixture_sampling_gap=false; fixture_packets=true; fixture_silent_start=false;
                fixture_hold_search_failure=false; fixture_create_failures=fixture_start_failures=0;
                HostingFixtureDisconnect(); if(!frames(12)) return false;
                control(1); if(!until([&]{return (inspect()&12)==12;})) return false;
                fixture_game.native_gameplay->server_type=type;
                control(13); control(21); control(5); if(!frames(60)) return false;
                control(finite?11:12); if(!frames(8)) return false;
                const auto before=fixture_starts; control(2);
                return until([&]{return fixture_starts>before && (inspect()&16);});
            };
            const auto enter_target=[&](int signon,bool missing_metrics=false) {
                const auto key=queue(0);
                fixture_game.native_game_started=true; fixture_game.native_state=7;
                fixture_game.signon=signon; fixture_game.background=fixture_game.loopback=false;
                fixture_game.identity.channel=8000; fixture_game.identity.created+=1.;
                fixture_game.identity.server={static_cast<std::uint32_t>(key>>16),static_cast<std::uint16_t>(key)};
                fixture_game.map=signon==6?"maps/c1m1_hotel.bsp":"";
                fixture_game.ping_ms=40.; fixture_game.loss=.01; fixture_game.choke=.01;
                if(missing_metrics) { fixture_game.loss.reset(); fixture_game.choke.reset(); }
                return frames(8);
            };
            // In every phase: lobby first, then next target. Failed recreation
            // preserves the frozen queue and cannot report exhaustion early.
            for(int phase=0;phase<4;++phase) {
                if(!setup(phase%2?"dedicated":"group",true) || queue(1)!=2) return fail_view(330+phase);
                const auto target=queue(0),count=queue(2);
                if(phase>0 && !enter_target(phase==1?1:phase==2?2:6)) return fail_view(334+phase);
                const auto starts=fixture_starts,creates=fixture_creates;
                if(phase==2) fixture_create_failures=2;
                HostingFixtureDisconnect();
                if(!until([&]{return fixture_creates>creates;})) return fail_view(338+phase);
                if(queue(0)!=target || !(inspect()&16) || queue(2)!=count) return fail_view(342+phase);
                if(!until([&]{return fixture_starts>starts && queue(0)!=target;}) || !(inspect()&16) ||
                   queue(1)!=2 || queue(2)!=count || (inspect()&256) || (phase==2 && fixture_creates<creates+3)) return fail_view(346+phase);
                // The final server fails. Main/compact success-close preferences
                // do not override final failure: reopen main in a restored lobby.
                if(inspect()&1) control(10);
                fixture_game.native_search_failed=true;
                if(!until([&]{return !(inspect()&16);}) || (inspect()&13)!=13 || (inspect()&2) ||
                   queue(4)!=static_cast<unsigned>(HostMatchPhase::Exhausted)) return fail_view(350+phase);
            }
            // A permanently unknown sampler first executes cleanup. When it
            // returns, the existing task resumes without a manual decision.
            if(!setup("group",true)) return fail_view(354);
            const auto unknown_target=queue(0); const auto unknown_starts=fixture_starts,unknown_disconnects=fixture_disconnects;
            fixture_sampling_gap=true;
            if(!until([&]{return fixture_disconnects>unknown_disconnects;}) || !(inspect()&16) || (inspect()&256)) return fail_view(355);
            fixture_sampling_gap=false;
            if(!until([&]{return fixture_starts>unknown_starts && queue(0)!=unknown_target;}) || !(inspect()&16)) return fail_view(356);
            // Insufficient quality metrics and loading timeout both trigger the
            // same automatic recovery, rather than waiting for ContinuePlaying.
            for(bool missing_quality:{false,true}) {
                if(!setup("group",true) || !enter_target(missing_quality?6:2,missing_quality)) return fail_view(357);
                const auto key=queue(0); const auto before=fixture_starts;
                if(missing_quality) { fixture_game.loss.reset(); fixture_game.choke.reset(); }
                if(!until([&]{return fixture_starts>before && queue(0)!=key;}) || !(inspect()&16) || (inspect()&256)) return fail_view(358);
            }
            // Both unrestricted modes restart repeatedly. No finite queue or
            // total-duration failure is introduced by unknown/search errors.
            for(const char* type:{"official","dedicated"}) {
                if(!setup(type,false)) return fail_view(359);
                for(int attempt=0;attempt<3;++attempt) {
                    const auto before=fixture_starts;
                    if(attempt==1) {
                        fixture_game.native_state=4; // Native handover stopped making progress.
                    } else fixture_game.native_search_failed=true;
                    if(!until([&]{return fixture_starts>before;}) || !(inspect()&16) || (inspect()&256)) return fail_view(360+attempt);
                }
            }
            // Cancellation during recovery invalidates the pending work. It
            // must not restart after a delayed creation/connection result.
            HostingFixtureDisconnect();
            if(!frames(3)) return fail_view(363);
            control(100+static_cast<int>(HostTaskAction::CancelSearch));
            if(!until([&]{return !(inspect()&16);})) return fail_view(364);
            const auto final_starts=fixture_starts;
            if(!frames(80) || fixture_starts!=final_starts || !(inspect()&1)) return fail_view(365);
            device->Release(); d3d->Release(); DestroyWindow(window);
            std::error_code cleanup; std::filesystem::remove_all(test_directory,cleanup);
            return 0;
        }
        control(1); if(!frames(15) || (inspect()&77)!=77 || queue(5)!=500000) return fail_view(222); // Main + room + host + rendered room; no layout drift.
        control(4); if(!frames(5) || !(inspect()&128)) return fail_view(223);
        fixture_game.native_host=false; fixture_game.native_session=2345; fixture_room(true,false);
        if(!frames(8) || (inspect()&12)!=4 || !(inspect()&64) || !(inspect()&128)) return fail_view(224);
        fixture_game.native_host=true; fixture_game.native_session=3456; fixture_room(true,true);
        if(!frames(8) || !(inspect()&8) || !(inspect()&128)) return fail_view(225);
        control(2); if(!frames(65) || !(inspect()&16) || fixture_starts!=1) return fail_view(226); // Native search stays unbounded.
        control(100+static_cast<int>(lobbyscreening::HostTaskAction::CancelSearch));
        if(!frames(12) || (inspect()&16) || !(inspect()&1) || !fixture_cancels || fixture_disconnects) return fail_view(227);
        fixture_game.native_gameplay->server_type="group";
        control(5); if(!frames(60)) return fail_view(233);
        // Tutorial capture: in-room host with the server picker and choices.
        { std::vector<std::uint32_t> px; UINT w=0,h=0;
          if (!capture_pixels(device,px,w,h) || !save_capture(L"hosting-room-preview.bmp",px,w,h)) return fail_view(247); }
        control(2); if(!frames(8) || !(inspect()&16) || queue(1)<=3 || queue(1)!=queue(2)) return fail_view(233); // All pages, not just the three visible rows.
        // Tutorial capture: active host match task with target and address.
        { std::vector<std::uint32_t> px; UINT w=0,h=0;
          if (!capture_pixels(device,px,w,h) || !save_capture(L"hosting-task-preview.bmp",px,w,h)) return fail_view(248); }
        const auto first_target=queue(0),frozen_count=queue(2);
        control(6); // A refresh/clear on the other page cannot change this run's frozen rows.
        control(100+static_cast<int>(lobbyscreening::HostTaskAction::Skip));
        if(!frames(65) || !(inspect()&16) || queue(0)==first_target || queue(2)!=frozen_count) return fail_view(234);
        control(100+static_cast<int>(lobbyscreening::HostTaskAction::CancelSearch));
        if(!frames(12) || (inspect()&16) || !(inspect()&1)) return fail_view(235);
        // Transient permission ambiguity never removes the normal buttons or
        // blocks a player's cancellation during the synchronization grace.
        fixture_game.native_gameplay->server_type="official"; if(!frames(8)) return fail_view(236);
        control(2); if(!frames(8) || !(inspect()&16)) return fail_view(236);
        fixture_room(true,false);
        const auto cancels_before_permission=fixture_cancels;
        if(!frames(8) || !(inspect()&16) || (inspect()&256)) return fail_view(239);
        control(100+static_cast<int>(lobbyscreening::HostTaskAction::CancelSearch));
        if(!frames(12) || (inspect()&16) || fixture_cancels<=cancels_before_permission) return fail_view(250);
        fixture_room(true,true);
        fixture_game.native_state=2; if(!frames(8)) return fail_view(239);
        control(2); if(!frames(8) || !(inspect()&16)) return fail_view(236);
        fixture_game.native_state=4; if(!frames(8)) return fail_view(236);
        const auto cancels_before_handover=fixture_cancels;
        const auto disconnects_before_handover=fixture_disconnects;
        control(100+static_cast<int>(lobbyscreening::HostTaskAction::CancelSearch));
        if(!frames(15) || (inspect()&16) || fixture_cancels!=cancels_before_handover || fixture_disconnects!=disconnects_before_handover+1) return fail_view(237);
        fixture_disconnects=0;
        control(1); if(!frames(15)) return fail_view(238);
        fixture_game.native_state=2;
        fixture_game.native_gameplay->server_type="local"; if(!frames(8)) return fail_view(228);
        control(3); control(2); if(!frames(8) || !(inspect()&16)) return fail_view(228);
        control(100+static_cast<int>(lobbyscreening::HostTaskAction::CancelPlugin));
        if(!frames(8) || (inspect()&16) || !(inspect()&1) || fixture_disconnects) return fail_view(229);
        const auto menus_before_local=dispatches();
        fixture_game.native_game_started=true; fixture_game.native_state=7;
        fixture_game.signon=6; fixture_game.loopback=true; fixture_game.background=false;
        fixture_game.identity.channel=5678; fixture_game.identity.created=1.; fixture_game.identity.server={0x7f000001,27015};
        fixture_game.map="maps/c1m1_hotel.bsp";
        if(!frames(85) || (inspect()&16) || !(inspect()&1) || dispatches()<menus_before_local+3 || fixture_disconnects) return fail_view(265); // A cancelled task can finish loading; the remaining main window still releases the mouse after native UI settles.
        fixture_game.native_game_started=false; fixture_game.signon=0; fixture_game.identity.channel=0;
        fixture_game.loopback=false; fixture_game.map.clear();
        fixture_game.native_state=2; if(!frames(8)) return fail_view(230);
        control(2); if(!frames(8)) return fail_view(230);
        fixture_game.native_game_started=true; fixture_game.native_state=7;
        fixture_game.signon=6; fixture_game.loopback=true; fixture_game.background=false;
        fixture_game.identity.channel=5678; fixture_game.identity.created=2.; fixture_game.identity.server={0x7f000001,27015};
        fixture_game.map="maps/c1m1_hotel.bsp";
        if(!frames(18) || (inspect()&19) || !(inspect()&32)) return fail_view(231); // Local skips quality; all windows close.
        control(10); if(!frames(15) || !(inspect()&1)) return fail_view(232); // Success close must not repeat on reopen.
        HostingFixtureDisconnect(); if(!frames(15)) return fail_view(240);
        control(1); if(!frames(15)) return fail_view(240);
        fixture_game.native_gameplay->server_type="group"; control(3); control(5);
        if(!frames(60)) return fail_view(240);
        const auto play_target=[&]() {
            const auto key=queue(0); if(!key) return false;
            fixture_game.native_game_started=true; fixture_game.native_state=7; fixture_game.signon=6;
            fixture_game.loopback=fixture_game.background=false; fixture_game.identity.channel=5678;
            fixture_game.identity.created+=1.;
            fixture_game.identity.server={static_cast<std::uint32_t>(key>>16),static_cast<std::uint16_t>(key)};
            fixture_game.map="maps/c1m1_hotel.bsp"; fixture_game.ping_ms=40.; fixture_game.loss=.01; fixture_game.choke=.01;
            return frames(12) && (inspect()&16);
        };
        control(2); if(!frames(8) || !play_target()) return fail_view(240);
        if(queue(5)!=500000) return fail_view(259); // Hundreds of repaints must not rewrite the divider ratio.
        control(7); if(!frames(8) || (inspect()&512)) return fail_view(260); // Narrow main footer wraps above its clipped body.
        control(10); if(!frames(8) || !(inspect()&2) || (inspect()&512)) return fail_view(261); // Same actions fit the compact footer.
        control(10); control(8); if(!frames(8) || (inspect()&512)) return fail_view(262);
        const auto disconnects_before_stop=fixture_disconnects;
        control(100+static_cast<int>(lobbyscreening::HostTaskAction::StopOnly));
        if(!frames(8) || (inspect()&16) || !(inspect()&1) || fixture_disconnects!=disconnects_before_stop || !fixture_game.identity.channel) return fail_view(241);
        fixture_game.native_game_started=false; fixture_game.native_state=2; fixture_game.signon=0;
        fixture_game.identity.channel=0; fixture_game.map.clear(); if(!frames(8)) return fail_view(242);
        control(2); if(!frames(8) || !play_target()) return fail_view(242);
        const auto switched_target=queue(0);
        control(100+static_cast<int>(lobbyscreening::HostTaskAction::Switch));
        if(!frames(145) || !(inspect()&16) || queue(0)==switched_target || fixture_disconnects!=disconnects_before_stop+1 || !(inspect()&1)) return fail_view(243);
        if(!play_target()) return fail_view(244);
        control(100+static_cast<int>(lobbyscreening::HostTaskAction::DisconnectAndStop));
        if(!frames(15) || (inspect()&16) || !(inspect()&1) || fixture_game.identity.channel || fixture_disconnects!=disconnects_before_stop+2) return fail_view(245);
        control(1); if(!frames(15)) return fail_view(246);
        fixture_game.native_gameplay->server_type="group"; control(3); if(!frames(8)) return fail_view(246);
        control(2); if(!frames(8) || !play_target()) return fail_view(246);
        const auto mismatch_target=queue(0);
        fixture_game.identity.server.ip^=1; fixture_game.identity.created+=1.; // Unknown current target recovers automatically.
        if(!frames(145) || !(inspect()&16) || queue(0)==mismatch_target || fixture_disconnects!=disconnects_before_stop+3) return fail_view(248);
        control(100+static_cast<int>(lobbyscreening::HostTaskAction::CancelSearch));
        if(!frames(12) || (inspect()&16)) return fail_view(248);
        fixture_game.native_game_started=false; fixture_game.native_state=2; fixture_game.signon=0;
        fixture_game.identity.channel=0; fixture_game.map.clear(); if(!frames(8)) return fail_view(249);
        control(2); if(!frames(8) || !play_target()) return fail_view(249);
        control(100+static_cast<int>(lobbyscreening::HostTaskAction::Close));
        if(!frames(8) || (inspect()&19) || !fixture_game.identity.channel || fixture_disconnects!=disconnects_before_stop+3) return fail_view(247);
        control(10); // User reopens the plugin; inactive background work is intentionally slow.
        HostingFixtureDisconnect(); if(!frames(12)) return fail_view(251);
        control(1); if(!frames(15) || !fixture_game.native_gameplay) return fail_view(251);
        fixture_game.native_gameplay->server_type="local"; if(!frames(8)) return fail_view(251);
        control(19); // Leave wall-clock room for slow D3D hosts; still verify one shared deadline.
        const auto retry_base=fixture_starts;
        fixture_start_failures=2; fixture_start_times.clear(); control(2);
        if(!frames(130) || !(inspect()&16) || fixture_starts!=retry_base+3 || fixture_start_times.size()!=3) return fail_view(252);
        if(fixture_start_times[1]-fixture_start_times[0]<1000 || fixture_start_times[2]-fixture_start_times[1]<1000) return fail_view(253);
        const auto deadline_before=queue(3);
        HostingFixtureDisconnect(); // A failed local launch must rebuild and retry within its original deadline.
        if(!frames(145) || !(inspect()&16) || fixture_starts!=retry_base+4 || queue(3)>=deadline_before-2000) return fail_view(254);
        const auto before_gap=queue(3); fixture_sampling_gap=true;
        if(!frames(160) || !(inspect()&16) || (inspect()&256)) return fail_view(263); // A blocking map-load sampling gap holds effects without making a permanent ownership decision.
        fixture_sampling_gap=false;
        if(!frames(8) || !(inspect()&16) || (inspect()&256) || queue(3)>=before_gap-3000) return fail_view(264); // Resume only from fresh evidence, preserving the deadline.
        control(100+static_cast<int>(lobbyscreening::HostTaskAction::CancelPlugin)); if(!frames(8)) return fail_view(255);
        control(20);
        fixture_game.native_state=2; fixture_game.native_gameplay->server_type="official";
        fixture_start_failures=1; fixture_failure=lobbyscreening::NativeFailure::Unavailable;
        if(!frames(8)) return fail_view(255); control(2);
        if(!frames(160) || !(inspect()&16) || (inspect()&256)) return fail_view(256); // Early failures enter recovery, not final failure.
        fixture_failure=lobbyscreening::NativeFailure::Retry;
        control(100+static_cast<int>(lobbyscreening::HostTaskAction::CancelSearch));
        if(!frames(12) || (inspect()&16)) return fail_view(256);
        fixture_silent_start=true; const auto silent_starts=fixture_starts; control(2);
        if(!frames(370) || (inspect()&256) || !(inspect()&16) || fixture_starts<silent_starts+2) return fail_view(257); // Unknown acceptance is recovered and retried serially.
        control(100+static_cast<int>(lobbyscreening::HostTaskAction::CancelSearch));
        if(!frames(12) || (inspect()&16)) return fail_view(258);
        // An explicit no-server failure must recover even if the transient
        // search state was never sampled, with no endpoint or network reply.
        for(bool finite:{false,true}) {
            HostingFixtureDisconnect(); if(!frames(12)) return fail_view(286);
            control(1); if(!frames(15)) return fail_view(286);
            fixture_game.native_gameplay->server_type=finite?"group":"dedicated";
            control(finite?11:12); fixture_silent_start=true;
            if(!frames(8)) return fail_view(286);
            control(2); if(!frames(8) || !(inspect()&16)) return fail_view(287);
            const auto old_target=queue(0);
            const auto starts_before_failure=fixture_starts,cancels_before_failure=fixture_cancels;
            fixture_hold_search_failure=true; fixture_game.native_search_failed=true;
            if(!frames(8) || !(inspect()&8192) || (inspect()&1024) || fixture_starts!=starts_before_failure || fixture_cancels<=cancels_before_failure) return fail_view(288);
            control(10); if(!frames(8) || !(inspect()&2) || !(inspect()&8192)) return fail_view(289);
            fixture_hold_search_failure=false; fixture_game.native_search_failed=false; fixture_silent_start=false;
            if(!frames(85) || !(inspect()&16) || (inspect()&(8192|1024)) || fixture_starts!=starts_before_failure+1 || (finite && queue(0)==old_target)) return fail_view(290);
            control(100+static_cast<int>(lobbyscreening::HostTaskAction::CancelSearch));
            if(!frames(15) || (inspect()&16)) return fail_view(291);
        }
        // Admission is earlier than a playable map. Exercise the real overlay
        // controller and both footers with addresses that have not replied yet,
        // then a reply, loading, and each connection-preserving/destructive action.
        fixture_silent_start=false;
        using Action=lobbyscreening::HostTaskAction;
        const auto mask=[](std::initializer_list<Action> actions) {
            unsigned value=0; for(auto action:actions) value|=1u<<static_cast<unsigned>(action); return value;
        };
        for(int variant=0;variant<5;++variant) {
            HostingFixtureDisconnect(); fixture_packets=false; if(!frames(12)) return fail_view(270);
            control(1); if(!frames(15)) return fail_view(270);
            const bool local=variant==1,finite=variant>=3;
            fixture_game.native_gameplay->server_type=variant==0?"official":local?"local":variant==4?"group":"dedicated";
            control(13); control(finite?11:12); if(!frames(8)) return fail_view(270);
            control(2); if(!frames(8) || !(inspect()&16)) return fail_view(271);
            auto target=queue(0); if(!target) target=(static_cast<std::uint64_t>(0x7f00000a)<<16)|27015;
            fixture_game.identity.channel=7000+variant; fixture_game.identity.created=10.+variant;
            fixture_game.identity.server={static_cast<std::uint32_t>(target>>16),static_cast<std::uint16_t>(target)};
            fixture_game.native_game_started=true; fixture_game.native_state=5;
            fixture_game.signon=1; fixture_game.loopback=local; fixture_game.received_bytes=0;
            fixture_game.map.clear(); fixture_game.ping_ms=20;
            const auto waiting=local?mask({Action::CancelPlugin}):finite?mask({Action::CancelSearch,Action::Skip}):mask({Action::CancelSearch});
            if(!frames(8) || (inspect()&(1024|2048|4096)) || queue(6)!=waiting) return fail_view(272); // Address + cached ping + Start still waits.
            fixture_packets=true;
            if(!frames(8) || (inspect()&2048)) return fail_view(273);
            if(!local && (!(inspect()&1024) || !(inspect()&4096))) return fail_view(274); // Map-less response already admits.
            if(local && (inspect()&1024)) return fail_view(275);
            fixture_game.signon=2;
            const auto admitted=local?mask({Action::Close,Action::CancelPlugin}):variant==0?
                mask({Action::Close,Action::DisconnectAndStop,Action::StopOnly}):
                mask({Action::Close,Action::Switch,Action::DisconnectAndStop,Action::StopOnly});
            if(!frames(8) || !(inspect()&1024) || !(inspect()&4096) || (inspect()&2048) || queue(6)!=admitted) return fail_view(276);
            fixture_sampling_gap=true;
            if(!frames(30) || !(inspect()&1024) || queue(6)!=admitted) return fail_view(277);
            fixture_sampling_gap=false;
            control(10); if(!frames(8) || !(inspect()&2) || queue(6)!=admitted || (inspect()&512)) return fail_view(278);
            control(10); if(!frames(8) || queue(6)!=admitted || (inspect()&512)) return fail_view(279);
            const auto disconnects=fixture_disconnects;
            const auto action=variant==0?Action::StopOnly:local?Action::CancelPlugin:variant==2?Action::DisconnectAndStop:variant==3?Action::Switch:Action::Close;
            control(100+static_cast<int>(action));
            if(variant==3) {
                if(!frames(145) || !(inspect()&16) || (inspect()&1024) || queue(0)==target || fixture_disconnects!=disconnects+1 || queue(6)!=waiting) return fail_view(280);
                control(100+static_cast<int>(Action::CancelSearch)); if(!frames(12) || (inspect()&16)) return fail_view(281);
            } else if(variant==2) {
                if(!frames(15) || (inspect()&16) || fixture_disconnects!=disconnects+1 || fixture_game.identity.channel || !(inspect()&1)) return fail_view(282);
            } else {
                if(!frames(8) || (inspect()&16) || fixture_disconnects!=disconnects || !fixture_game.identity.channel) return fail_view(283);
                if(variant==4) { if(inspect()&3) return fail_view(284); control(10); if(!frames(8)) return fail_view(284); }
                else if(!(inspect()&1)) return fail_view(285);
            }
        }
        // Confirmed manual actions keep their semantics while a task is
        // active; unknown transports are now covered by the recovery fixture.
        // Start remembers the complete accepted profile, not the draft from
        // creation or later settings edits. Reload the files to model a restart.
        HostingFixtureDisconnect(); if(!frames(12)) return fail_view(292);
        control(1); if(!frames(15)) return fail_view(292);
        fixture_game.native_gameplay->mode="realism"; fixture_game.native_gameplay->difficulty="hard";
        fixture_game.native_gameplay->host_campaign="L4D2C3"; fixture_game.native_gameplay->chapter=2;
        fixture_game.native_gameplay->server_type="local";
        control(13); if(!frames(8)) return fail_view(292);
        control(2); if(!frames(8) || !(inspect()&16)) return fail_view(292);
        const auto default_directory=plugin_directory/L"LobbyScreening"/L"local";
        lobbyscreening::HostProfile remembered_host;
        std::string remembered_error;
        if(!checkpoint_load_host_profile(default_directory/L"hosting-default.json",remembered_host,remembered_error) ||
           remembered_host.mode!="realism" || remembered_host.difficulty!="hard" || remembered_host.host_campaign!="L4D2C3" ||
           remembered_host.chapter!=2 || remembered_host.server_type!="local" || !remembered_host.observe_quality || remembered_host.auto_close) return fail_view(293);
        control(100+static_cast<int>(lobbyscreening::HostTaskAction::CancelPlugin)); if(!frames(8)) return fail_view(293);
        fixture_game.native_state=2; if(!frames(8)) return fail_view(293);
        control(16); if(!frames(12)) return fail_view(293); // An accepted settings edit only changes last.json.
        lobbyscreening::HostProfile draft_host;
        if(!checkpoint_load_host_profile(plugin_directory/L"LobbyScreening"/L"user"/L"hosting"/L"last.json",draft_host,remembered_error) || draft_host.host_campaign!="L4D2C4") return fail_view(294);
        HostingFixtureDisconnect(); if(!frames(12)) return fail_view(294);
        control(15); control(14); if(!frames(15) || !fixture_game.native_gameplay ||
           fixture_game.native_gameplay->host_campaign!="L4D2C3" || fixture_game.native_gameplay->difficulty!="hard" ||
           fixture_game.native_gameplay->chapter!=2 || fixture_game.native_gameplay->server_type!="local") return fail_view(295);
        // Loading a matching default must not share the hosting snapshot.
        lobbyscreening::MatchProfile remembered_match; remembered_match.search.mode="versus";
        remembered_match.search.available_slots=3; remembered_match.campaigns={"L4D2C2"}; remembered_match.auto_join=true;
        if(!lobbyscreening::save_match_profile(default_directory/L"matching-default.json",remembered_match,remembered_error)) return fail_view(296);
        HostingFixtureDisconnect(); if(!frames(12)) return fail_view(296);
        control(15); control(17); if(!frames(8)) return fail_view(296);
        lobbyscreening::MatchProfile loaded_default;
        if(!checkpoint_load_match_profile(plugin_directory/L"LobbyScreening"/L"user"/L"matching"/L"last.json",loaded_default,remembered_error) ||
           loaded_default.campaigns!=remembered_match.campaigns || !loaded_default.auto_join ||
           !lobbyscreening::same_search_options(loaded_default.search,remembered_match.search)) return fail_view(296);
        // An idle hidden plugin does not render ImGui or resume native work.
        // Background is off: retain the hotkey without any game sampling.
        if(inspect()&1) control(10);
        if(!frames(12)) return fail_view(297);
        const auto idle_samples=fixture_samples,idle_starts=fixture_starts,idle_cancels=fixture_cancels,idle_disconnects=fixture_disconnects,idle_menus=dispatches();
        if(!frames(35) || fixture_samples!=idle_samples) return fail_view(297);
        if(!frames(90) || fixture_samples!=idle_samples ||
           fixture_starts!=idle_starts || fixture_cancels!=idle_cancels || fixture_disconnects!=idle_disconnects ||
           dispatches()!=idle_menus || (inspect()&3)) return fail_view(298);
        device->Release(); d3d->Release(); DestroyWindow(window);
        std::error_code cleanup; std::filesystem::remove_all(test_directory,cleanup);
        return 0;
    }
    if (matching_test) {
        HMODULE steam = LoadLibraryW(argv[5]);
        if (!steam) return fail_view(149);
        auto set_scenario = reinterpret_cast<void (__cdecl*)(int)>(GetProcAddress(steam, "FakeSteamSetScenario"));
        auto steam_pump = reinterpret_cast<void (__cdecl*)()>(GetProcAddress(steam, "FakeSteamPump"));
        auto requests = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(steam, "FakeSteamRequests"));
        auto last_distance = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(steam, "FakeSteamLastDistance"));
        auto last_limit = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(steam, "FakeSteamLastResultLimit"));
        auto last_slots = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(steam, "FakeSteamLastSlots"));
        auto last_near = reinterpret_cast<bool (__cdecl*)(const char*, int)>(GetProcAddress(steam, "FakeSteamLastNear"));
        auto has_string = reinterpret_cast<bool (__cdecl*)(const char*, const char*, int)>(GetProcAddress(steam, "FakeSteamHasString"));
        auto has_number = reinterpret_cast<bool (__cdecl*)(const char*, int, int)>(GetProcAddress(steam, "FakeSteamHasNumber"));
        if (!set_scenario || !steam_pump || !requests || !last_distance || !last_limit || !last_slots || !last_near || !has_string || !has_number) return fail_view(150);
        set_scenario(2);
        const auto fail_ui = [&](int code) {
            std::vector<std::uint32_t> pixels;
            UINT width = 0, height = 0;
            if (capture_pixels(device, pixels, width, height)) save_capture(L"matching-ui-failure.bmp", pixels, width, height);
            std::fprintf(stderr, "Matching UI check failed: %d\n", code);
            return code;
        };
        const auto match_directory = plugin_directory / L"LobbyScreening" / L"user" / L"matching";
        const auto host_directory = plugin_directory / L"LobbyScreening" / L"user" / L"hosting";
        const auto persist_maps = [&](const wchar_t* name, const std::vector<std::string>& expected) {
            if (!click(110, 584)) return false;
            for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return false;
            for (const wchar_t character : std::wstring(name)) SendMessageW(window, WM_CHAR, character, 0);
            if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return false;
            SendMessageW(window, WM_KEYDOWN, VK_RETURN, 1);
            if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return false;
            SendMessageW(window, WM_KEYUP, VK_RETURN, 0);
            if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return false;
            lobbyscreening::MatchProfile profile;
            std::string error;
            return checkpoint_load_match_profile(match_directory / (std::wstring(name) + L".json"), profile, error) && profile.campaigns == expected &&
                lobbyscreening::same_search_options(profile.search, matching_conditions.search);
        };
        if (!click(35, 100)) return fail_ui(151);
        // Edit a newly added field in the matching page, then verify it through
        // saves, reloads and the actual fake Steam request below.
        if (!click(1100, 136)) return fail_ui(184);
        BYTE edit_keys[256]{};
        if (!GetKeyboardState(edit_keys)) return fail_ui(184);
        const BYTE previous_control = edit_keys[VK_CONTROL];
        edit_keys[VK_CONTROL] = 0x80;
        SetKeyboardState(edit_keys);
        SendMessageW(window, WM_KEYDOWN, VK_CONTROL, 1);
        SendMessageW(window, WM_KEYDOWN, 'A', 1);
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_ui(184);
        SendMessageW(window, WM_KEYUP, 'A', 0);
        SendMessageW(window, WM_KEYUP, VK_CONTROL, 0);
        edit_keys[VK_CONTROL] = previous_control;
        SetKeyboardState(edit_keys);
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_ui(184);
        SendMessageW(window, WM_CHAR, L'2', 0);
        SendMessageW(window, WM_CHAR, L'9', 0);
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_ui(184);
        matching_conditions.search.result_limit = 29;
        // Verify each cell and the checkbox through persisted selection, rather
        // than only checking the screenshot or the final number of rows.
        if (!click(180, 208) || !persist_maps(L"ByTitle", {"L4D2C1"})) return fail_ui(173);
        if (!click(335, 208) || !persist_maps(L"ByVersion", {})) return fail_ui(174);
        if (!click(400, 208) || !persist_maps(L"ByAuthor", {"L4D2C1"})) return fail_ui(175);
        if (!click(105, 208) || !persist_maps(L"ByCheckbox", {})) return fail_ui(176);
        if (!click(475, 208) || !persist_maps(L"ByWhitespace", {"L4D2C1"})) return fail_ui(177);
        if (!click(180, 227)) return fail_ui(151);
        if (!click(110, 584)) return fail_ui(162); // Save only matching conditions.
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_ui(162);

        for (wchar_t character : std::wstring(L"MatchTest")) SendMessageW(window, WM_CHAR, character, 0);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_ui(164);
        SendMessageW(window, WM_KEYDOWN, VK_RETURN, 1);
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_ui(165);
        SendMessageW(window, WM_KEYUP, VK_RETURN, 0);
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_ui(165);
        lobbyscreening::MatchProfile saved_match;
        std::string profile_error;
        if (!checkpoint_load_match_profile(match_directory / L"MatchTest.json", saved_match, profile_error) || saved_match.campaigns.size() != 2) return fail_ui(165);
        if (!lobbyscreening::same_search_options(saved_match.search, matching_conditions.search)) return fail_ui(179);
        if (std::filesystem::exists(host_directory / L"MatchTest.json")) return fail_ui(166);
        if (!click(180, 120) || !click(150, 584)) return fail_ui(167); // Clear all maps, then reload the saved two.
        if (!click(155, 345)) return fail_ui(168); // Direct creation persists default gameplay immediately, with no confirmation page.
        lobbyscreening::HostProfile direct_host;
        if (!checkpoint_load_host_profile(host_directory / L"last.json", direct_host, profile_error) || direct_host.host_campaign != "L4D2C1") return fail_ui(168);
        pump();
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_ui(168); // Unsupported offline engine reports failure safely.
        if (!click(110, 412)) return fail_ui(168);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_ui(168);

        for (wchar_t character : std::wstring(L"HostTest")) SendMessageW(window, WM_CHAR, character, 0);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_ui(169);
        SendMessageW(window, WM_KEYDOWN, VK_RETURN, 1);
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_ui(170);
        SendMessageW(window, WM_KEYUP, VK_RETURN, 0);
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_ui(170);
        lobbyscreening::HostProfile saved_host;
        if (!checkpoint_load_host_profile(host_directory / L"HostTest.json", saved_host, profile_error) || saved_host.host_campaign != "L4D2C1") return fail_ui(170);
        saved_host.host_campaign = "L4D2C3";
        if (!lobbyscreening::save_host_profile(host_directory / L"HostTest.json", saved_host, profile_error)) return fail_ui(170);
        if (!click(150, 412)) return fail_ui(170); // Loading a host profile dispatches Create immediately.
        if (!checkpoint_load_host_profile(host_directory / L"last.json", direct_host, profile_error) || direct_host.host_campaign != "L4D2C3") return fail_ui(170);
        pump();
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_ui(170);
        if (!checkpoint_load_match_profile(match_directory / L"MatchTest.json", saved_match, profile_error) || saved_match.campaigns.size() != 2) return fail_ui(171);
        if (!click(435, 345) || requests() != 1) return fail_ui(172);
        lobbyscreening::MatchProfile last_started_match;
        if(!checkpoint_load_match_profile(plugin_directory/L"LobbyScreening"/L"local"/L"matching-default.json",last_started_match,profile_error) ||
           last_started_match.campaigns!=saved_match.campaigns ||
           !lobbyscreening::same_search_options(last_started_match.search,matching_conditions.search)) return fail_ui(186);
        if (last_distance() != 3 || last_limit() != 29 || last_slots() != 2 || !last_near("match_rank", 42) ||
            !has_string("match_only", "yes", 0) || !has_string("Game:mode", "coop", 0) || !has_string("Game:difficulty", "hard", 0) ||
            !has_number("match_number", 8, -2) || has_string("disabled_match", "no", 0) || has_number("disabled_match_number", 999, 0) ||
            has_string("channel_only", "yes", 0)) return fail_ui(180);
        lobbyscreening::FilterConfig channel_saved;
        if (!checkpoint_load_filter_config(last_path, channel_saved, profile_error) || !lobbyscreening::same_filter_config(channel_saved, channel_conditions)) return fail_ui(181);
        steam_pump();
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(152);
        pump();
        if (dispatches() != 2) return fail_view(153);
        if (!toggle()) return fail_view(154);
        if (argc == 7) {
            std::vector<std::uint32_t> pixels;
            UINT width = 0, height = 0;
            if (!capture_pixels(device, pixels, width, height) || !save_capture(argv[6], pixels, width, height)) return fail_view(158);
        }
        const int previous_mouse_down = forwarded_mouse_down;
        // Background is off. Closing the main sheet ends matching rather than
        // silently keeping a compact sheet; every subsequent click reaches game.
        if (!click(1100, 620) || forwarded_mouse_down != previous_mouse_down + 1) return fail_ui(159);
        if (!click(100, 350) || forwarded_mouse_down != previous_mouse_down + 2) return fail_ui(155);
        if (!click(1050, 692) || forwarded_mouse_down != previous_mouse_down + 3) return fail_ui(160);
        if (!click(1100, 620) || forwarded_mouse_down != previous_mouse_down + 4) return fail_ui(161);
        if (!toggle()) return fail_view(156);
        pump();
        if (dispatches() != 3) return fail_view(157);
        // Returning to the channel must use only its own saved Steam conditions.
        // The keyword field now precedes the channel search buttons.
        if (!click(35, 80) || !click(355, 44) || requests() != 2) return fail_ui(182);
        if (last_distance() != 0 || last_limit() != 11 || last_slots() != 3 || !last_near("", 0) ||
            !has_string("channel_only", "yes", 0) || !has_string("Game:mode", "versus", 0) ||
            has_string("match_only", "yes", 0) || has_number("match_number", 8, -2)) return fail_ui(183);
        device->Release();
        d3d->Release();
        DestroyWindow(window);
        std::error_code cleanup_error;
        std::filesystem::remove_all(test_directory, cleanup_error);
        return fail_view(0);
    }
    if (matching_preview) {
        if (!click(35, 100)) return fail_view(145);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(146);
    }
    if (group_preview) {
        if (!click(35, 132)) return fail_view(185);
    }
    if (group_test) {
        const auto fail_group=[&](int code) { std::vector<std::uint32_t> pixels; UINT width=0,height=0;
            if(capture_pixels(device,pixels,width,height)) save_capture(L"server-ui-failure.bmp",pixels,width,height); std::fprintf(stderr,"Server UI check failed: %d\n",code); return code; };
        HMODULE steam = LoadLibraryW(argv[5]); if (!steam) return fail_group(186);
        auto server_pump = reinterpret_cast<void (__cdecl*)()>(GetProcAddress(steam, "FakeServersPump"));
        auto server_requests = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(steam, "FakeServersRequests"));
        auto valid = reinterpret_cast<bool (__cdecl*)()>(GetProcAddress(steam, "FakeServersValid"));
        if (!server_pump || !server_requests || !valid || !click(35,132) || !click(120,80)) return fail_group(187);
        for (int i = 0; i < 12; ++i) {
            server_pump(); Sleep(100);
            if (FAILED(device->Present(nullptr,nullptr,nullptr,nullptr))) return fail_group(188);
        }
        if (server_requests() < 2 || !valid() || !click(145,163) || !click(935,139)) return fail_group(189);
        for(int frame=0;frame<6;++frame) { server_pump(); Sleep(110);
            if(FAILED(device->Present(nullptr,nullptr,nullptr,nullptr))) return fail_group(190); }
        // Force the ordinary persistence timer, then inspect the record produced
        // by an actual list selection and manual detail refresh.
        Sleep(2100);
        if (FAILED(device->Present(nullptr,nullptr,nullptr,nullptr))) return fail_group(190);
        std::map<std::uint64_t,lobbyscreening::GroupServer> servers;
        std::string error;
        if (!checkpoint_load_group_servers(plugin_directory / L"LobbyScreening" / L"local" / L"servers.sqlite3", servers, error) || servers.size() != 7) return fail_group(191);
        if (std::none_of(servers.begin(),servers.end(),[](const auto& item) { return item.second.rules_known && item.second.players_known; })) return fail_group(192);
        const auto filters_path=plugin_directory / L"LobbyScreening" / L"user" / L"server" / L"filters.json";
        // Chips select independently; cancel preserves the rules, and delete
        // removes the full selection in a single persisted update.
        if(!click(1040,455)) return fail_group(194);
        for(wchar_t c:std::wstring(L"测试")) SendMessageW(window,WM_CHAR,c,0);
        if(!click(1253,455)) return fail_group(194);
        Sleep(400); if(FAILED(device->Present(nullptr,nullptr,nullptr,nullptr))) return fail_group(194);
        lobbyscreening::GroupFilters saved_filters;
        if(!checkpoint_load_group_filters(filters_path,saved_filters,error) || saved_filters.keywords!=std::vector<std::string>{"测试"}) return fail_group(195);
        if(!click(1040,455)) return fail_group(196);
        for(wchar_t c:std::wstring(L"第二个")) SendMessageW(window,WM_CHAR,c,0);
        if(!click(1253,455)) return fail_group(196);
        if(!click(905,475) || !click(950,475) || !click(1240,433)) return fail_group(196); // Cancel selection.
        if(!checkpoint_load_group_filters(filters_path,saved_filters,error) || saved_filters.keywords.size()!=2) return fail_group(196);
        // Tutorial capture: server tab with a selected row, refreshed details
        // and two keyword rules on screen.
        { std::vector<std::uint32_t> px; UINT w=0,h=0;
          if (!capture_pixels(device,px,w,h) || !save_capture(L"server-ui-preview.bmp",px,w,h)) return fail_group(221); }
        if(!click(905,475) || !click(950,475) || !click(1195,433)) return fail_group(196);
        Sleep(400); if(FAILED(device->Present(nullptr,nullptr,nullptr,nullptr))) return fail_group(196);
        if(!checkpoint_load_group_filters(filters_path,saved_filters,error) || !saved_filters.keywords.empty()) return fail_group(197);
        // The independent panel split is persisted in local settings.
        const LPARAM split=MAKELPARAM(1100,411),moved=MAKELPARAM(1100,431);
        SendMessageW(window,WM_MOUSEMOVE,0,split); device->Present(nullptr,nullptr,nullptr,nullptr);
        SendMessageW(window,WM_LBUTTONDOWN,MK_LBUTTON,split); device->Present(nullptr,nullptr,nullptr,nullptr);
        SendMessageW(window,WM_MOUSEMOVE,MK_LBUTTON,moved); device->Present(nullptr,nullptr,nullptr,nullptr);
        SendMessageW(window,WM_LBUTTONUP,0,moved); device->Present(nullptr,nullptr,nullptr,nullptr);
        lobbyscreening::AppSettings layout;
        if(!checkpoint_load_app_settings(local_directory/L"settings.json",layout) || layout.server_panes[0]==2) return fail_group(198);
        // Bookmark the selected server, then verify each source owns its filters.
        if(!click(975,139)) return fail_group(199);
        if(!checkpoint_load_group_servers(plugin_directory/L"LobbyScreening"/L"local"/L"servers.sqlite3",servers,error) ||
           std::count_if(servers.begin(),servers.end(),[](const auto& item) { return item.second.favorite; })!=1) return fail_group(200);
        if(!click(173,117) || !click(120,80)) return fail_group(201); // Internet has no clan filter.
        for(int frame=0;frame<6;++frame) { server_pump(); Sleep(110); if(FAILED(device->Present(nullptr,nullptr,nullptr,nullptr))) return fail_group(201); }
        if(!checkpoint_load_group_servers(plugin_directory/L"LobbyScreening"/L"local"/L"servers.sqlite3",servers,error) || servers.size()!=14 || !valid()) return fail_group(202);
        if(!click(277,117)) return fail_group(203); // Favorites defaults to ignoring both rule lists.
        if(!click(895,475)) return fail_group(203); // The splitter moved the first rules panel down by 20px.
        lobbyscreening::GroupFilters favorites_filters;
        const auto favorites_path=filters_path.parent_path()/L"favorites-filters.json";
        if(!checkpoint_load_group_filters(favorites_path,favorites_filters,error) || !favorites_filters.use_keywords || favorites_filters.use_ips) return fail_group(204);
        if(!checkpoint_load_group_filters(filters_path,saved_filters,error) || !saved_filters.use_keywords) return fail_group(205);
        // Column headers remain unchanged while the body scrolls.
        if (!click(680,133) || !click(120,80) || !click(120,80)) return fail_group(193);
        // Clear only the fixture favorite. The confirmation must show both
        // lines; restoring must remove the temp database and retain the row.
        if(!click(238,74)) return fail_group(215);
        SendMessageW(window,WM_KEYDOWN,VK_RETURN,1);
        if(FAILED(device->Present(nullptr,nullptr,nullptr,nullptr))) return fail_group(216);
        SendMessageW(window,WM_KEYUP,VK_RETURN,0);
        if(FAILED(device->Present(nullptr,nullptr,nullptr,nullptr))) return fail_group(216);
        const auto staged=plugin_directory/L"LobbyScreening"/L"temp"/L"favorites-clear.sqlite3";
        if(!std::filesystem::exists(staged)) return fail_group(217);
        if(!checkpoint_load_group_servers(local_directory/L"servers.sqlite3",servers,error) ||
           std::any_of(servers.begin(),servers.end(),[](const auto& item) { return item.second.favorite; })) return fail_group(218);
        if(!click(1195,80) || std::filesystem::exists(staged)) return fail_group(219);
        if(!checkpoint_load_group_servers(local_directory/L"servers.sqlite3",servers,error) ||
           std::count_if(servers.begin(),servers.end(),[](const auto& item) { return item.second.favorite; })!=1) return fail_group(220);
        device->Release(); d3d->Release(); DestroyWindow(window);
        std::error_code group_cleanup_error;
        std::filesystem::remove_all(test_directory, group_cleanup_error);
        return fail_view(0);
    }
    if (settings_preview) {
        if (!click(40, 675)) return fail_view(147);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(148);
    }
    if (maximize_test) {
        // The main window captures its own controls, while the game menu
        // outside it remains usable. Drags keep ownership through release.
        const int down_before=forwarded_mouse_down,up_before=forwarded_mouse_up;
        if(!click(30,45) || forwarded_mouse_down!=down_before+1 || forwarded_mouse_up!=up_before+1) return fail_view(211);
        if(!click(300,310) || forwarded_mouse_down!=down_before+1 || forwarded_mouse_up!=up_before+1) return fail_view(212);
        const auto drag_mouse=[&](int from_x,int from_y,int to_x,int to_y) {
            SendMessageW(window,WM_MOUSEMOVE,0,MAKELPARAM(from_x,from_y)); device->Present(nullptr,nullptr,nullptr,nullptr);
            SendMessageW(window,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(from_x,from_y)); device->Present(nullptr,nullptr,nullptr,nullptr);
            SendMessageW(window,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(to_x,to_y)); device->Present(nullptr,nullptr,nullptr,nullptr);
            SendMessageW(window,WM_LBUTTONUP,0,MAKELPARAM(to_x,to_y)); device->Present(nullptr,nullptr,nullptr,nullptr);
        };
        drag_mouse(310,172,50,172);
        if(forwarded_mouse_up!=up_before+1) return fail_view(213);
        drag_mouse(50,172,310,172);
        if(forwarded_mouse_down!=down_before+2 || forwarded_mouse_up!=up_before+2) return fail_view(214);
        lobbyscreening::WindowGeometry geometry;
        const auto window_path = local_directory / L"window.json";
        const auto original_size = [&]() {
            return geometry.x == 180 && geometry.y == 90 && geometry.width == 1000 && geometry.height == 620;
        };
        if (!click(1150, 100)) return fail_view(122);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(123);
        if (!checkpoint_load_window_geometry(window_path, geometry) || !geometry.maximized || !original_size()) return fail_view(124);
        if (!click(1250, 9)) return fail_view(125);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(126);
        if (!checkpoint_load_window_geometry(window_path, geometry) || geometry.maximized || !original_size()) return fail_view(127);
        if (!click(1150, 100)) return fail_view(128);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(129);
        if (!toggle()) return fail_view(130);
        pump();
        if (!toggle()) return fail_view(131);
        pump();
        if (!click(1250, 9)) return fail_view(132);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(133);
        if (!checkpoint_load_window_geometry(window_path, geometry) || geometry.maximized || !original_size()) return fail_view(134);
        device->Release();
        d3d->Release();
        DestroyWindow(window);
        std::error_code cleanup_error;
        std::filesystem::remove_all(test_directory, cleanup_error);
        return fail_view(0);
    }
    if (controls_test) {
        auto registrations = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(cvar_module, "FakeRegisteredCount"));
        auto registration_thread = reinterpret_cast<DWORD (__cdecl*)()>(GetProcAddress(cvar_module, "FakeRegistrationThread"));
        auto invoke = reinterpret_cast<bool (__cdecl*)(const char*)>(GetProcAddress(cvar_module, "FakeInvokeLobby"));
        if (!registrations || !registration_thread || !invoke || registrations() != 1 || registration_thread() != GetCurrentThreadId()) return fail_view(91);
        const auto command = [&](const char* argument) {
            if (!invoke(argument) || FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return false;
            pump();
            return SUCCEEDED(device->Present(nullptr, nullptr, nullptr, nullptr));
        };
        if (!command("open") || dispatches() != 1) return fail_view(92);
        if (!command("toggle") || dispatches() != 1 || !command("close") || dispatches() != 1) return fail_view(93);
        if (!command("toggle") || dispatches() != 2 || !command("close") || dispatches() != 2) return fail_view(94);
        if (!command(nullptr) || dispatches() != 3 || !command("unknown") || dispatches() != 3) return fail_view(95);
        if (!click(40, 675)) return fail_view(96);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(97);
        if (!click(430, 192)) return fail_view(98);
        BYTE custom_keys[256]{};
        std::copy(std::begin(saved), std::end(saved), std::begin(custom_keys));
        custom_keys[VK_CONTROL] = 0x80;
        custom_keys[VK_SHIFT] = 0;
        SetKeyboardState(custom_keys);
        SendMessageW(window, WM_KEYDOWN, VK_F8, 1);
        SetKeyboardState(saved);
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(99);
        SendMessageW(window, WM_KEYUP, VK_F8, 0);
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(100);
        const auto settings_path = local_directory / L"settings.json";
        lobbyscreening::AppSettings settings;
        if (!checkpoint_load_app_settings(settings_path, settings) || settings.hotkey.key != VK_F8 ||
            !settings.hotkey.control || settings.hotkey.shift || settings.show_debug) return fail_view(101);
        if (!click(411, 352) || !checkpoint_load_app_settings(settings_path, settings) || !settings.show_debug) return fail_view(102);
        if (!click(411, 352) || !checkpoint_load_app_settings(settings_path, settings) || settings.show_debug) return fail_view(119);
        if (!click(411, 352) || !checkpoint_load_app_settings(settings_path, settings) || !settings.show_debug) return fail_view(120);
        if (std::filesystem::exists(log_directory)) return fail_view(103);
        // The sheet stays within the main window, blocks the background and
        // cannot be dragged like the previous independent settings window.
        lobbyscreening::WindowGeometry before_sheet,after_sheet;
        if(!checkpoint_load_window_geometry(local_directory/L"window.json",before_sheet)) return fail_view(208);
        const LPARAM sheet_start=MAKELPARAM(600,123),sheet_end=MAKELPARAM(680,175);
        SendMessageW(window,WM_MOUSEMOVE,0,sheet_start); device->Present(nullptr,nullptr,nullptr,nullptr);
        SendMessageW(window,WM_LBUTTONDOWN,MK_LBUTTON,sheet_start); device->Present(nullptr,nullptr,nullptr,nullptr);
        SendMessageW(window,WM_MOUSEMOVE,MK_LBUTTON,sheet_end); device->Present(nullptr,nullptr,nullptr,nullptr);
        SendMessageW(window,WM_LBUTTONUP,0,sheet_end); device->Present(nullptr,nullptr,nullptr,nullptr);
        if(!checkpoint_load_window_geometry(local_directory/L"window.json",after_sheet) || before_sheet.x!=after_sheet.x || before_sheet.y!=after_sheet.y || before_sheet.width!=after_sheet.width) return fail_view(208);
        if(!click(320,173) || !click(320,196) || !click(320,219) || !click(320,241)) return fail_view(209);
        // About and files are categories of the same modal, not extra windows.
        if(!click(35,100) || !click(984,123)) return fail_view(210);
        std::vector<std::uint32_t> sheet_pixels; UINT sheet_width=0,sheet_height=0;
        if(!capture_pixels(device,sheet_pixels,sheet_width,sheet_height)) return fail_view(210);
        const auto channel_pixel=sheet_pixels[static_cast<std::size_t>(68)*sheet_width+20];
        const auto matching_pixel=sheet_pixels[static_cast<std::size_t>(100)*sheet_width+20];
        if((channel_pixel&0xff)<=(matching_pixel&0xff)) return fail_view(210); // Background page did not change.
        if (!command("close")) return fail_view(104);
        if (!toggle()) return fail_view(105);
        pump();
        if (dispatches() != 3) return fail_view(106);
        SetKeyboardState(custom_keys);
        SendMessageW(window, WM_KEYDOWN, VK_F8, 1);
        SetKeyboardState(saved);
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(107);
        SendMessageW(window, WM_KEYUP, VK_F8, 0);
        pump();
        if (dispatches() != 4 || FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(108);
        if (!click(1250, 9)) return fail_view(109);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(110);
        lobbyscreening::WindowGeometry geometry;
        const auto window_path = local_directory / L"window.json";
        if (!checkpoint_load_window_geometry(window_path, geometry) || !geometry.maximized) return fail_view(111);
        if (!click(1250, 9)) return fail_view(112);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(113);
        if (!checkpoint_load_window_geometry(window_path, geometry) || geometry.maximized) return fail_view(114);
        device->Release();
        d3d->Release();
        DestroyWindow(window);
        std::error_code cleanup_error;
        std::filesystem::remove_all(test_directory, cleanup_error);
        return fail_view(0);
    }
    if (ime_test) {
        const auto rect=reinterpret_cast<float(__cdecl*)(const char*,int)>(GetProcAddress(module,"ChannelFixtureRect"));
        const auto show=reinterpret_cast<void(__cdecl*)(const char*)>(GetProcAddress(module,"ChannelFixtureReveal"));
        if(!rect || !show)return fail_view(41);
        const auto at=[&](const char* key){show(key);for(int i=0;i<3;++i)if(FAILED(device->Present(nullptr,nullptr,nullptr,nullptr)))return false;
            return click(static_cast<int>(rect(key,0)+rect(key,2)/2),static_cast<int>(rect(key,1)+rect(key,3)/2));};
        if (!IsWindowUnicode(window)) return fail_view(53);
        HIMC original_context = ImmGetContext(window);
        if (original_context) {
            ImmReleaseContext(window, original_context);
            ImmAssociateContext(window, nullptr);
        }
        if (!at("keyword")) return fail_view(41);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(42);
        pump();
        if (original_context) {
            HIMC active_context = ImmGetContext(window);
            if (!active_context) return fail_view(45);
            ImmReleaseContext(window, active_context);
        }
        if (!SendMessageW(window, WM_UNICHAR, UNICODE_NOCHAR, 0)) return fail_view(46);
        SendMessageW(window, WM_IME_CHAR, L'中', 0);
        SendMessageW(window, WM_CHAR, L'文', 0);
        SendMessageW(window, WM_UNICHAR, L'龘', 0);
        for (int frame = 0; frame < 4; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(42);
        if (!at("save_profile")) return fail_view(43);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(44);
        if (!at("profile_name")) return fail_view(47);
        for (wchar_t character : std::wstring(L"中文配置")) SendMessageW(window, WM_IME_CHAR, character, 0);
        for (int frame = 0; frame < 4; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(48);
        if (!at("confirm_save")) return fail_view(49);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(50);
        const auto saved_config = config_directory / L"中文配置.json";
        std::ifstream config(saved_config, std::ios::binary);
        const std::string contents((std::istreambuf_iterator<char>(config)), std::istreambuf_iterator<char>());
        if (!config && !config.eof()) return fail_view(51);
        lobbyscreening::FilterConfig ime_saved;
        std::string parse_error;
        if(!lobbyscreening::load_filter_config(saved_config,ime_saved,parse_error) || ime_saved.keyword!=u8"中文龘") return fail_view(52);
    }
    if (profile_test) {
        HMODULE steam = LoadLibraryW(argv[5]);
        if (!steam) return fail_view(57);
        auto set_scenario = reinterpret_cast<void (__cdecl*)(int)>(GetProcAddress(steam, "FakeSteamSetScenario"));
        auto steam_pump = reinterpret_cast<void (__cdecl*)()>(GetProcAddress(steam, "FakeSteamPump"));
        auto requests = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(steam, "FakeSteamRequests"));
        if (!set_scenario || !steam_pump || !requests) return fail_view(58);
        set_scenario(1);
        const auto rect=reinterpret_cast<float(__cdecl*)(const char*,int)>(GetProcAddress(module,"ChannelFixtureRect"));if(!rect)return fail_view(57);
        const auto show=reinterpret_cast<void(__cdecl*)(const char*)>(GetProcAddress(module,"ChannelFixtureReveal"));if(!show)return fail_view(57);
        const auto reveal=[&](const char* key){show(key);for(int i=0;i<3;++i)if(FAILED(device->Present(nullptr,nullptr,nullptr,nullptr)))return false;return true;};
        const auto at=[&](const char* key){return reveal(key) && click(static_cast<int>(rect(key,0)+rect(key,2)/2),static_cast<int>(rect(key,1)+rect(key,3)/2));};

        lobbyscreening::FilterConfig remembered;
        std::string error, source;
        const auto read_last = [&]() {
            return checkpoint_load_filter_config(last_path, remembered, error, &source, true);
        };
        if (!read_last() || source != "Alpha.json") return fail_view(59);
        if (!at("search") || requests() != 1 || !read_last() || source != "Alpha.json") return fail_view(60);
        if (!at("profile_Beta") || !at("load_profile")) return fail_view(61);
        if (!read_last() || source != "Beta.json" || remembered.display.campaign_filter != lobbyscreening::CampaignFilter::Addon) return fail_view(62);
        steam_pump();
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(63);
        if (!at("search") || requests() != 2 || !read_last() || source != "Beta.json") return fail_view(64);
        steam_pump();
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr)) || !at("search")) return fail_view(65);
        if (!reveal("keyword") || !at("keyword")) return fail_view(66);
        SendMessageW(window, WM_CHAR, L'x', 0);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(67);
        if (!read_last() || !source.empty() || remembered.keyword != "x") return fail_view(68);
        if (!at("save_profile")) return fail_view(69);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(70);
        if (!at("profile_name")) return fail_view(71);
        for (wchar_t character : std::wstring(L"Saved")) SendMessageW(window, WM_CHAR, character, 0);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(72);
        if (!at("confirm_save")) return fail_view(73);
        const auto saved_path = config_directory / L"Saved.json";
        if (!std::filesystem::exists(saved_path) || !read_last() || source != "Saved.json" || remembered.keyword != "x") return fail_view(74);
        if (!reveal("keyword") || !at("keyword")) return fail_view(75);
        SendMessageW(window, WM_CHAR, L'y', 0);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(76);
        if (!read_last() || !source.empty() || remembered.keyword != "xy") return fail_view(78);
        lobbyscreening::FilterConfig saved_profile;
        if (!checkpoint_load_filter_config(saved_path, saved_profile, error) || saved_profile.keyword != "x") return fail_view(79);
        if (!at("profile_Alpha") || !at("delete_profile")) return fail_view(80);
        if (!std::filesystem::exists(alpha_path) || !at("cancel_delete") || !std::filesystem::exists(alpha_path)) return fail_view(81);
        if (!at("delete_profile") || !at("confirm_delete")) return fail_view(82);
        if (std::filesystem::exists(alpha_path) || !std::filesystem::exists(beta_path) || !std::filesystem::exists(last_path)) return fail_view(83);
        if (!at("profile_default") || !at("delete_profile") || !at("confirm_delete") ||
            !std::filesystem::exists(last_path) || !std::filesystem::exists(config_directory / L"default.json")) return fail_view(88);
        Sleep(1050);
        if (!at("profile_Saved") || !at("load_profile")) return fail_view(84);
        if (!read_last() || source != "Saved.json" || remembered.keyword != "x") return fail_view(85);
        if (!at("delete_profile") || !std::filesystem::exists(saved_path) || !at("confirm_delete")) return fail_view(86);
        if (std::filesystem::exists(saved_path) || !read_last() || !source.empty() || remembered.keyword != "x") return fail_view(87);
        if (!(reveal("add_string") && at("add_string")) || !read_last() || !source.empty() || remembered.search.string_filters.size() != 1 ||
            !remembered.search.string_filters[0].enabled || !remembered.search.string_filters[0].key.empty()) return fail_view(89);
    }
    if (layout_test) {
        HMODULE steam = LoadLibraryW(argv[5]);
        if (!steam) return fail_view(92);
        auto set_scenario = reinterpret_cast<void (__cdecl*)(int)>(GetProcAddress(steam, "FakeSteamSetScenario"));
        auto steam_pump = reinterpret_cast<void (__cdecl*)()>(GetProcAddress(steam, "FakeSteamPump"));
        auto requests = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(steam, "FakeSteamRequests"));
        if (!set_scenario || !steam_pump || !requests) return fail_view(93);
        const auto rect=reinterpret_cast<float(__cdecl*)(const char*,int)>(GetProcAddress(module,"ChannelFixtureRect"));if(!rect)return fail_view(93);
        const auto at=[&](const char* key){return click(static_cast<int>(rect(key,0)+rect(key,2)/2),static_cast<int>(rect(key,1)+rect(key,3)/2));};
        set_scenario(2);
        if (requests() != 0 || dispatches() != 1) return fail_view(144);
        if (!at("search")) return fail_view(94);
        steam_pump();
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(95);
        if (!at("first_row")) return fail_view(96);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(141);
        std::vector<std::uint32_t> before, after;
        UINT width = 0, height = 0;
        if (!capture_pixels(device, before, width, height) || width != 1280 || height != 720) return fail_view(115);
        const auto selected_before_sort = before;
        std::fprintf(stderr,"Header %.0f,%.0f %.0fx%.0f Row %.0f,%.0f %.0fx%.0f\n",rect("id_header",0),rect("id_header",1),rect("id_header",2),rect("id_header",3),rect("first_row",0),rect("first_row",1),rect("first_row",2),rect("first_row",3));
        if (!at("id_header") || !at("first_row")) return fail_view(138);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(142);
        if (!capture_pixels(device, after, width, height)) return fail_view(138);
        const auto selected_after_sort = after;
        if (!at("id_header") || !at("first_row")) return fail_view(139);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(143);
        if (!capture_pixels(device, before, width, height)) return fail_view(139);
        const auto detail_difference = [width](const std::vector<std::uint32_t>& first, const std::vector<std::uint32_t>& second) {
            int count = 0;
            // Compare stable facts only; the right column contains a live clock.
            for (int row = 595; row < 700; ++row) for (int column = 95; column < 480; ++column) {
                const auto index = static_cast<std::size_t>(row) * width + column;
                if (first[index] != second[index]) ++count;
            }
            return count;
        };
        const int sorted_difference = detail_difference(selected_before_sort, selected_after_sort);
        const int restored_difference = detail_difference(selected_before_sort, before);
        if (sorted_difference < 500 || restored_difference > 100) {
            std::fprintf(stderr, "Sort selection differences: reversed=%d restored=%d\n", sorted_difference, restored_difference);
            return fail_view(140);
        }
        for (const auto& position : {std::pair<int, int>{150, 350}, std::pair<int, int>{300, 640}}) {
            SendMessageW(window, WM_MOUSEMOVE, 0, MAKELPARAM(position.first, position.second));
            if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(97);
            for (int step = 0; step < 15; ++step) {
                SendMessageW(window, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(-WHEEL_DELTA)), MAKELPARAM(position.first, position.second));
                if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return fail_view(98);
            }
        }
        if (!capture_pixels(device, after, width, height)) return fail_view(116);
        const auto changed = [&](int left, int top, int right, int bottom) {
            int count = 0;
            for (int row = top; row < bottom; ++row) for (int column = left; column < right; ++column) {
                const auto index = static_cast<std::size_t>(row) * width + column;
                if (before[index] != after[index]) ++count;
            }
            return count;
        };
        const int header_top=static_cast<int>(rect("id_header",1));
        const int header_changes = changed(95, header_top, 900, header_top+static_cast<int>(rect("id_header",3))-1);
        const int list_changes = changed(95, header_top+30, 900, 530);
        const int detail_changes = changed(95, 578, 900, 700);
        if (header_changes > 2 * (900 - 95) || list_changes < 500 || detail_changes < 500) {
            std::fprintf(stderr, "Scrolled pixels changed: header=%d list=%d detail=%d\n", header_changes, list_changes, detail_changes);
            return fail_view(117);
        }
        // Locate the frozen Join button independently of the resizable divider.
        int join_top=720,join_bottom=0;
        for(int row=500;row<700;++row) {
            int blue=0;
            for(int column=static_cast<int>(rect("join_game",0)+8);column<static_cast<int>(rect("join_game",0)+rect("join_game",2)-8);++column) {
                const auto p=after[static_cast<std::size_t>(row)*width+column];
                const int b=p&255,g=(p>>8)&255,r=(p>>16)&255;
                if(b>60 && b>r+30 && g>r+20) ++blue;
            }
            if(blue>30) { join_top=(std::min)(join_top,row); join_bottom=row; }
        }
        if(join_bottom<=join_top) return fail_view(118);
        int blue_pixels = 0;
        int border_pixels = 0;
        int pulse_x=static_cast<int>(rect("join_game",0)+8),pulse_y=join_top,contrast=-1;
        for (int row = join_top; row <= join_bottom; ++row) for (int column = static_cast<int>(rect("join_game",0)+8); column < static_cast<int>(rect("join_game",0)+rect("join_game",2)-8); ++column) {
            const auto pixel = after[static_cast<std::size_t>(row) * width + column];
            const int blue = pixel & 0xff, green = (pixel >> 8) & 0xff, red = (pixel >> 16) & 0xff;
            if (blue > 60 && blue > red + 30 && green > red + 20) ++blue_pixels;
        }
        if (blue_pixels < 300) return fail_view(118);
        for(int sample=0;sample<17;++sample){border_pixels=0;contrast=-1;
        for (int row = join_top-3; row <= join_bottom+3; ++row) for (int column = static_cast<int>(rect("join_game",0)-3); column < static_cast<int>(rect("join_game",0)+rect("join_game",2)+3); ++column) {
            const auto pixel = after[static_cast<std::size_t>(row) * width + column];
            const int blue = pixel & 0xff, green = (pixel >> 8) & 0xff, red = (pixel >> 16) & 0xff;
            if (red > 150 && green > 110 && red > blue + 60) {
                ++border_pixels;
                if(red-blue>contrast) { contrast=red-blue; pulse_x=column; pulse_y=row; }
            }
        }
            if(border_pixels>=20)break;Sleep(200);
            if(FAILED(device->Present(nullptr,nullptr,nullptr,nullptr)) || !capture_pixels(device,after,width,height))return fail_view(136);
        }
        if (border_pixels < 20) return fail_view(135);
        int darkest = 765, brightest = 0;
        for (int sample = 0; sample < 6; ++sample) {
            Sleep(200);
            if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr)) || !capture_pixels(device, after, width, height)) return fail_view(136);
            const auto pixel = after[static_cast<std::size_t>(pulse_y) * width + pulse_x];
            const int brightness = static_cast<int>(pixel & 0xff) + static_cast<int>((pixel >> 8) & 0xff) + static_cast<int>((pixel >> 16) & 0xff);
            darkest = (std::min)(darkest, brightness);
            brightest = (std::max)(brightest, brightness);
        }
        if (brightest - darkest < 35) return fail_view(137);
    }
    if ((argc == 5 && !ime_test && !hotkey_restart_test) || compact_preview || matching_preview || settings_preview || group_preview) {
        IDirect3DSurface9* target = nullptr;
        IDirect3DSurface9* copy = nullptr;
        if (FAILED(device->GetRenderTarget(0, &target))) return 16;
        D3DSURFACE_DESC desc{};
        if (FAILED(target->GetDesc(&desc)) || FAILED(device->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &copy, nullptr)) || FAILED(device->GetRenderTargetData(target, copy))) return 17;
        D3DLOCKED_RECT pixels{};
        if (FAILED(copy->LockRect(&pixels, nullptr, D3DLOCK_READONLY))) return 18;
        BITMAPFILEHEADER header{};
        BITMAPINFOHEADER info{};
        header.bfType = 0x4d42;
        header.bfOffBits = sizeof(header) + sizeof(info);
        header.bfSize = header.bfOffBits + desc.Width * desc.Height * 4;
        info.biSize = sizeof(info);
        info.biWidth = static_cast<LONG>(desc.Width);
        info.biHeight = static_cast<LONG>(desc.Height);
        info.biPlanes = 1;
        info.biBitCount = 32;
        info.biCompression = BI_RGB;
        std::ofstream screenshot(std::filesystem::path(argv[compact_preview || matching_preview || settings_preview || group_preview ? 5 : 4]), std::ios::binary);
        screenshot.write(reinterpret_cast<const char*>(&header), sizeof(header));
        screenshot.write(reinterpret_cast<const char*>(&info), sizeof(info));
        for (UINT row = desc.Height; row > 0; --row) screenshot.write(static_cast<const char*>(pixels.pBits) + (row - 1) * pixels.Pitch, desc.Width * 4);
        copy->UnlockRect();
        copy->Release();
        target->Release();
        if (!screenshot) return 19;
    }
    if (!toggle()) return 24;
    pump();
    if (dispatches() != 1 || !input_enabled() || input_changes() != 0) return 25;
    if (!toggle()) return 27;
    pump();
    if (dispatches() != 2 || !arguments_valid() || !input_enabled() || input_changes() != 0) return 28;
    for (int failure_mode = 1; failure_mode <= 6; ++failure_mode) {
        if (!toggle()) return 33;
        set_mode(failure_mode);
        if (!toggle()) return 34;
        pump();
        if (dispatches() != 2 || !input_enabled() || input_changes() != 0) return 35;
    }
    if (!toggle()) return 36;
    set_mode(0);
    if (!toggle() || !toggle()) return 37;
    pump();
    if (dispatches() != 2) return 38;
    if (!toggle()) return 39;
    pump();
    if (dispatches() != 3 || !arguments_valid()) return 40;
    if (FAILED(device->Reset(&parameters))) return 10;
    if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 11;
    SendMessageW(window,WM_QUERYENDSESSION,0,0);
    if (!std::filesystem::exists(config_directory / L"default.json")) return 12;
    if (!std::filesystem::exists(local_directory / L"window.json")) return 13;
    if (std::filesystem::exists(log_directory)) return 14;
    if (std::filesystem::exists(local_appdata / L"LobbyScreening")) return 15;
    device->Release();
    d3d->Release();
    DestroyWindow(window);
    std::error_code cleanup_error;
    std::filesystem::remove_all(test_directory, cleanup_error);
    return 0;
}
