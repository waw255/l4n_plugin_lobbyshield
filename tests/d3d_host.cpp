#include "l4n_plugin.h"
#include "config.h"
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
#include <windows.h>

LRESULT CALLBACK test_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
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

int wmain(int argc, wchar_t** argv) {
    if (argc != 4 && argc != 5 && argc != 6) return 1;
    const bool ansi_window = argc == 5 && std::wstring(argv[4]) == L"--ime-ansi";
    const bool ime_test = ansi_window || (argc == 5 && std::wstring(argv[4]) == L"--ime");
    const bool controls_test = argc == 5 && std::wstring(argv[4]) == L"--controls";
    const bool hotkey_restart_test = argc == 5 && std::wstring(argv[4]) == L"--hotkey-restart";
    const bool maximize_test = argc == 5 && std::wstring(argv[4]) == L"--maximize-restore";
    const bool profile_test = argc == 6 && std::wstring(argv[4]) == L"--profiles";
    const bool layout_test = argc == 6 && std::wstring(argv[4]) == L"--layout-check";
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
    const auto config_directory = plugin_directory / L"LobbyScreening" / L"cfg";
    const auto alpha_path = config_directory / L"Alpha.cfg";
    const auto beta_path = config_directory / L"Beta.cfg";
    const auto last_path = config_directory / L"last.cfg";
    if (profile_test) {
        lobbyscreening::FilterConfig alpha, beta;
        beta.display.campaign_filter = lobbyscreening::CampaignFilter::Addon;
        std::string error;
        if (!lobbyscreening::save_filter_config(alpha_path, alpha, error) ||
            !lobbyscreening::save_filter_config(beta_path, beta, error) ||
            !lobbyscreening::save_filter_config(last_path, alpha, error, "Alpha.cfg", true)) return 54;
    }
    if (hotkey_restart_test) {
        lobbyscreening::AppSettings custom;
        custom.hotkey = {VK_F8, true, false, false};
        custom.show_debug = true;
        if (!lobbyscreening::save_app_settings(config_directory.parent_path() / L"settings.cfg", custom)) return 90;
    }
    if (maximize_test) {
        const lobbyscreening::WindowGeometry geometry{180, 90, 850, 520, false};
        if (!lobbyscreening::save_window_geometry(config_directory.parent_path() / L"window.cfg", geometry)) return 121;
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
                               0, 0, argc >= 5 ? 1296 : 640, argc >= 5 ? 759 : 480, nullptr, nullptr, instance, nullptr);
    }
    if (!window) return 5;
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) return 77;
    D3DPRESENT_PARAMETERS parameters{};
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_COPY;
    parameters.hDeviceWindow = window;
    parameters.BackBufferWidth = argc >= 5 ? 1280 : 640;
    parameters.BackBufferHeight = argc >= 5 ? 720 : 480;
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
        return SUCCEEDED(device->Present(nullptr, nullptr, nullptr, nullptr));
    };
    if (!toggle()) return 9;
    if (dispatches() != 0 || !input_enabled() || input_changes() != 0) return 22;
    pump();
    if (dispatches() != 1 || !arguments_valid() || dispatch_thread() != GetCurrentThreadId()) return 31;
    if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 32;
    if (maximize_test) {
        lobbyscreening::WindowGeometry geometry;
        const auto window_path = config_directory.parent_path() / L"window.cfg";
        const auto original_size = [&]() {
            return geometry.x == 180 && geometry.y == 90 && geometry.width == 850 && geometry.height == 520;
        };
        if (!click(1000, 100)) return 122;
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 123;
        if (!lobbyscreening::load_window_geometry(window_path, geometry) || !geometry.maximized || !original_size()) return 124;
        if (!click(1250, 9)) return 125;
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 126;
        if (!lobbyscreening::load_window_geometry(window_path, geometry) || geometry.maximized || !original_size()) return 127;
        if (!click(1000, 100)) return 128;
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 129;
        if (!toggle()) return 130;
        pump();
        if (!toggle()) return 131;
        pump();
        if (!click(1250, 9)) return 132;
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 133;
        if (!lobbyscreening::load_window_geometry(window_path, geometry) || geometry.maximized || !original_size()) return 134;
        device->Release();
        d3d->Release();
        DestroyWindow(window);
        std::error_code cleanup_error;
        std::filesystem::remove_all(test_directory, cleanup_error);
        return 0;
    }
    if (controls_test) {
        auto registrations = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(cvar_module, "FakeRegisteredCount"));
        auto registration_thread = reinterpret_cast<DWORD (__cdecl*)()>(GetProcAddress(cvar_module, "FakeRegistrationThread"));
        auto invoke = reinterpret_cast<bool (__cdecl*)(const char*)>(GetProcAddress(cvar_module, "FakeInvokeLobby"));
        if (!registrations || !registration_thread || !invoke || registrations() != 1 || registration_thread() != GetCurrentThreadId()) return 91;
        const auto command = [&](const char* argument) {
            if (!invoke(argument) || FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return false;
            pump();
            return SUCCEEDED(device->Present(nullptr, nullptr, nullptr, nullptr));
        };
        if (!command("open") || dispatches() != 1) return 92;
        if (!command("toggle") || dispatches() != 1 || !command("close") || dispatches() != 1) return 93;
        if (!command("toggle") || dispatches() != 2 || !command("close") || dispatches() != 2) return 94;
        if (!command(nullptr) || dispatches() != 3 || !command("unknown") || dispatches() != 3) return 95;
        if (!click(1244, 34)) return 96;
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 97;
        if (!click(399, 323)) return 98;
        BYTE custom_keys[256]{};
        std::copy(std::begin(saved), std::end(saved), std::begin(custom_keys));
        custom_keys[VK_CONTROL] = 0x80;
        custom_keys[VK_SHIFT] = 0;
        SetKeyboardState(custom_keys);
        SendMessageW(window, WM_KEYDOWN, VK_F8, 1);
        SetKeyboardState(saved);
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 99;
        SendMessageW(window, WM_KEYUP, VK_F8, 0);
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 100;
        const auto settings_path = config_directory.parent_path() / L"settings.cfg";
        lobbyscreening::AppSettings settings;
        if (!lobbyscreening::load_app_settings(settings_path, settings) || settings.hotkey.key != VK_F8 ||
            !settings.hotkey.control || settings.hotkey.shift || settings.show_debug) return 101;
        if (!click(379, 383) || !lobbyscreening::load_app_settings(settings_path, settings) || !settings.show_debug) return 102;
        if (!click(379, 383) || !lobbyscreening::load_app_settings(settings_path, settings) || settings.show_debug) return 119;
        if (!click(379, 383) || !lobbyscreening::load_app_settings(settings_path, settings) || !settings.show_debug) return 120;
        if (std::filesystem::exists(test_directory / L"neko" / L"LobbyScreening" / L"sessions")) return 103;
        if (!command("close")) return 104;
        if (!toggle()) return 105;
        pump();
        if (dispatches() != 3) return 106;
        SetKeyboardState(custom_keys);
        SendMessageW(window, WM_KEYDOWN, VK_F8, 1);
        SetKeyboardState(saved);
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 107;
        SendMessageW(window, WM_KEYUP, VK_F8, 0);
        pump();
        if (dispatches() != 4 || FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 108;
        if (!click(1250, 9)) return 109;
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 110;
        lobbyscreening::WindowGeometry geometry;
        const auto window_path = config_directory.parent_path() / L"window.cfg";
        if (!lobbyscreening::load_window_geometry(window_path, geometry) || !geometry.maximized) return 111;
        if (!click(1250, 9)) return 112;
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 113;
        if (!lobbyscreening::load_window_geometry(window_path, geometry) || geometry.maximized) return 114;
        device->Release();
        d3d->Release();
        DestroyWindow(window);
        std::error_code cleanup_error;
        std::filesystem::remove_all(test_directory, cleanup_error);
        return 0;
    }
    if (ime_test) {
        if (!IsWindowUnicode(window)) return 53;
        HIMC original_context = ImmGetContext(window);
        if (original_context) {
            ImmReleaseContext(window, original_context);
            ImmAssociateContext(window, nullptr);
        }
        if (!click(80, 258)) return 41;
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 42;
        pump();
        if (original_context) {
            HIMC active_context = ImmGetContext(window);
            if (!active_context) return 45;
            ImmReleaseContext(window, active_context);
        }
        if (!SendMessageW(window, WM_UNICHAR, UNICODE_NOCHAR, 0)) return 46;
        SendMessageW(window, WM_IME_CHAR, L'中', 0);
        SendMessageW(window, WM_CHAR, L'文', 0);
        SendMessageW(window, WM_UNICHAR, L'龘', 0);
        for (int frame = 0; frame < 4; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 42;
        if (!click(860, 100)) return 43;
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 44;
        if (!click(550, 359)) return 47;
        for (wchar_t character : std::wstring(L"中文配置")) SendMessageW(window, WM_IME_CHAR, character, 0);
        for (int frame = 0; frame < 4; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 48;
        if (!click(508, 379)) return 49;
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 50;
        const auto saved_config = plugin_directory / L"LobbyScreening" / L"cfg" / L"中文配置.cfg";
        std::ifstream config(saved_config, std::ios::binary);
        const std::string contents((std::istreambuf_iterator<char>(config)), std::istreambuf_iterator<char>());
        if (!config && !config.eof()) return 51;
        if (contents.find(u8"keyword \"中文龘\"") == std::string::npos) return 52;
    }
    if (profile_test) {
        HMODULE steam = LoadLibraryW(argv[5]);
        if (!steam) return 57;
        auto set_scenario = reinterpret_cast<void (__cdecl*)(int)>(GetProcAddress(steam, "FakeSteamSetScenario"));
        auto steam_pump = reinterpret_cast<void (__cdecl*)()>(GetProcAddress(steam, "FakeSteamPump"));
        auto requests = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(steam, "FakeSteamRequests"));
        if (!set_scenario || !steam_pump || !requests) return 58;
        set_scenario(1);
        lobbyscreening::FilterConfig remembered;
        std::string error, source;
        const auto read_last = [&]() {
            return lobbyscreening::load_filter_config(last_path, remembered, error, &source, true);
        };
        if (!read_last() || source != "Alpha.cfg") return 59;
        if (!click(30, 34) || requests() != 1 || !read_last() || source != "Alpha.cfg") return 60;
        if (!click(860, 171) || !click(920, 116)) return 61;
        if (!read_last() || source != "Beta.cfg" || remembered.display.campaign_filter != lobbyscreening::CampaignFilter::Addon) return 62;
        steam_pump();
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 63;
        if (!click(30, 34) || requests() != 2 || !read_last() || source != "Beta.cfg") return 64;
        steam_pump();
        if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr)) || !click(30, 34)) return 65;
        if (!click(80, 274)) return 66;
        SendMessageW(window, WM_CHAR, L'x', 0);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 67;
        if (!read_last() || !source.empty() || remembered.keyword != "x") return 68;
        if (!click(860, 116)) return 69;
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 70;
        if (!click(550, 359)) return 71;
        for (wchar_t character : std::wstring(L"Saved")) SendMessageW(window, WM_CHAR, character, 0);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 72;
        if (!click(508, 379)) return 73;
        const auto saved_path = config_directory / L"Saved.cfg";
        if (!std::filesystem::exists(saved_path) || !read_last() || source != "Saved.cfg" || remembered.keyword != "x") return 74;
        if (!click(80, 290)) return 75;
        SendMessageW(window, WM_CHAR, L'y', 0);
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 76;
        if (!read_last() || !source.empty() || remembered.keyword != "xy") return 78;
        lobbyscreening::FilterConfig saved_profile;
        if (!lobbyscreening::load_filter_config(saved_path, saved_profile, error) || saved_profile.keyword != "x") return 79;
        if (!click(860, 153) || !click(1030, 116)) return 80;
        if (!std::filesystem::exists(alpha_path) || !click(590, 379) || !std::filesystem::exists(alpha_path)) return 81;
        if (!click(1030, 116) || !click(535, 379)) return 82;
        if (std::filesystem::exists(alpha_path) || !std::filesystem::exists(beta_path) || !std::filesystem::exists(last_path)) return 83;
        if (!click(860, 223) || !click(1030, 132) || !click(535, 379) || !std::filesystem::exists(last_path)) return 88;
        if (!click(860, 188) || !click(920, 132)) return 84;
        if (!read_last() || source != "Saved.cfg" || remembered.keyword != "x") return 85;
        if (!click(1030, 116) || !std::filesystem::exists(saved_path) || !click(535, 379)) return 86;
        if (std::filesystem::exists(saved_path) || !read_last() || !source.empty() || remembered.keyword != "x") return 87;
        if (!click(40, 156) || !read_last() || !source.empty() || remembered.search.string_filters.size() != 1 ||
            !remembered.search.string_filters[0].enabled || !remembered.search.string_filters[0].key.empty()) return 89;
    }
    if (layout_test) {
        HMODULE steam = LoadLibraryW(argv[5]);
        if (!steam) return 92;
        auto set_scenario = reinterpret_cast<void (__cdecl*)(int)>(GetProcAddress(steam, "FakeSteamSetScenario"));
        auto steam_pump = reinterpret_cast<void (__cdecl*)()>(GetProcAddress(steam, "FakeSteamPump"));
        if (!set_scenario || !steam_pump) return 93;
        set_scenario(2);
        if (!click(30, 34)) return 94;
        steam_pump();
        for (int frame = 0; frame < 3; ++frame) if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 95;
        if (!click(35, 349)) return 96;
        std::vector<std::uint32_t> before, after;
        UINT width = 0, height = 0;
        if (!capture_pixels(device, before, width, height) || width != 1280 || height != 720) return 115;
        for (const int x_position : {150, 900}) {
            SendMessageW(window, WM_MOUSEMOVE, 0, MAKELPARAM(x_position, 500));
            if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 97;
            for (int step = 0; step < 15; ++step) {
                SendMessageW(window, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(-WHEEL_DELTA)), MAKELPARAM(x_position, 500));
                if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 98;
            }
        }
        if (!capture_pixels(device, after, width, height)) return 116;
        const auto changed = [&](int left, int top, int right, int bottom) {
            int count = 0;
            for (int row = top; row < bottom; ++row) for (int column = left; column < right; ++column) {
                const auto index = static_cast<std::size_t>(row) * width + column;
                if (before[index] != after[index]) ++count;
            }
            return count;
        };
        const int header_changes = changed(14, 324, 670, 339);
        const int list_changes = changed(14, 345, 670, 700);
        const int detail_changes = changed(715, 345, 1240, 700);
        if (header_changes > 2 * (670 - 14) || list_changes < 500 || detail_changes < 500) {
            std::fprintf(stderr, "Scrolled pixels changed: header=%d list=%d detail=%d\n", header_changes, list_changes, detail_changes);
            return 117;
        }
        int blue_pixels = 0;
        int border_pixels = 0;
        for (int row = 324; row < 339; ++row) for (int column = 714; column < 795; ++column) {
            const auto pixel = after[static_cast<std::size_t>(row) * width + column];
            const int blue = pixel & 0xff, green = (pixel >> 8) & 0xff, red = (pixel >> 16) & 0xff;
            if (blue > 60 && blue > red + 30 && green > red + 20) ++blue_pixels;
        }
        if (blue_pixels < 300) return 118;
        for (int row = 320; row < 343; ++row) for (int column = 710; column < 800; ++column) {
            const auto pixel = after[static_cast<std::size_t>(row) * width + column];
            const int blue = pixel & 0xff, green = (pixel >> 8) & 0xff, red = (pixel >> 16) & 0xff;
            if (red > 150 && green > 110 && red > blue + 60) ++border_pixels;
        }
        if (border_pixels < 20) return 135;
        int darkest = 765, brightest = 0;
        for (int sample = 0; sample < 6; ++sample) {
            Sleep(200);
            if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr)) || !capture_pixels(device, after, width, height)) return 136;
            const auto pixel = after[static_cast<std::size_t>(327) * width + 718];
            const int brightness = static_cast<int>(pixel & 0xff) + static_cast<int>((pixel >> 8) & 0xff) + static_cast<int>((pixel >> 16) & 0xff);
            darkest = (std::min)(darkest, brightness);
            brightest = (std::max)(brightest, brightness);
        }
        if (brightest - darkest < 60) return 137;
    }
    if (argc == 5 && !ime_test && !hotkey_restart_test) {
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
        std::ofstream screenshot(std::filesystem::path(argv[4]), std::ios::binary);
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
    if (!std::filesystem::exists(plugin_directory / L"LobbyScreening" / L"cfg" / L"default.cfg")) return 12;
    if (!std::filesystem::exists(plugin_directory / L"LobbyScreening" / L"window.cfg")) return 13;
    if (std::filesystem::exists(test_directory / L"neko" / L"LobbyScreening" / L"sessions")) return 14;
    if (std::filesystem::exists(local_appdata / L"LobbyScreening")) return 15;
    device->Release();
    d3d->Release();
    DestroyWindow(window);
    std::error_code cleanup_error;
    std::filesystem::remove_all(test_directory, cleanup_error);
    return 0;
}
