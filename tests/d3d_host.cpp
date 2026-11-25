#include "l4n_plugin.h"
#include <d3d9.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <windows.h>

LRESULT CALLBACK test_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    return DefWindowProcW(window, message, wparam, lparam);
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 3 && argc != 4) return 1;
    HMODULE input_module = LoadLibraryW(argv[2]);
    if (!input_module) return 20;
    auto input_enabled = reinterpret_cast<bool (__cdecl*)()>(GetProcAddress(input_module, "FakeInputEnabled"));
    auto input_changes = reinterpret_cast<int (__cdecl*)()>(GetProcAddress(input_module, "FakeInputChanges"));
    if (!input_enabled || !input_changes) return 21;
    wchar_t temp[MAX_PATH]{};
    if (!GetTempPathW(MAX_PATH, temp)) return 2;
    const auto test_directory = std::filesystem::path(temp) / (L"LobbyScreeningD3D-" + std::to_wstring(GetCurrentProcessId()));
    const auto plugin_directory = test_directory / L"neko" / L"plugins";
    const auto local_appdata = test_directory / L"localappdata";
    std::filesystem::create_directories(plugin_directory);
    std::filesystem::create_directories(local_appdata);
    if (!SetEnvironmentVariableW(L"LOCALAPPDATA", local_appdata.c_str())) return 3;
    const auto plugin_path = plugin_directory / L"LobbyScreening.dll";
    std::filesystem::copy_file(argv[1], plugin_path);
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW window_class{};
    window_class.lpfnWndProc = test_window_proc;
    window_class.hInstance = instance;
    window_class.lpszClassName = L"LobbyScreeningTestWindow";
    if (!RegisterClassW(&window_class)) return 4;
    HWND window = CreateWindowW(window_class.lpszClassName, L"LobbyScreening offline test", WS_OVERLAPPEDWINDOW,
                                0, 0, argc == 4 ? 1296 : 640, argc == 4 ? 759 : 480, nullptr, nullptr, instance, nullptr);
    if (!window) return 5;
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) return 77;
    D3DPRESENT_PARAMETERS parameters{};
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_COPY;
    parameters.hDeviceWindow = window;
    parameters.BackBufferWidth = argc == 4 ? 1280 : 640;
    parameters.BackBufferHeight = argc == 4 ? 720 : 480;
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
    keys[VK_SHIFT] = 0x80;
    SetKeyboardState(keys);
    SendMessageW(window, WM_KEYDOWN, VK_F10, 1);
    SetKeyboardState(saved);
    if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 9;
    if (input_enabled() || input_changes() != 1) return 22;
    if (argc == 4) {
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
        std::ofstream screenshot(std::filesystem::path(argv[3]), std::ios::binary);
        screenshot.write(reinterpret_cast<const char*>(&header), sizeof(header));
        screenshot.write(reinterpret_cast<const char*>(&info), sizeof(info));
        for (UINT row = desc.Height; row > 0; --row) screenshot.write(static_cast<const char*>(pixels.pBits) + (row - 1) * pixels.Pitch, desc.Width * 4);
        copy->UnlockRect();
        copy->Release();
        target->Release();
        if (!screenshot) return 19;
    }
    SendMessageW(window, WM_KEYUP, VK_F10, 0);
    if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 23;
    SetKeyboardState(keys);
    SendMessageW(window, WM_KEYDOWN, VK_F10, 1);
    SetKeyboardState(saved);
    if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 24;
    if (!input_enabled() || input_changes() != 2) return 25;
    SendMessageW(window, WM_KEYUP, VK_F10, 0);
    if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 26;
    SetKeyboardState(keys);
    SendMessageW(window, WM_KEYDOWN, VK_F10, 1);
    SetKeyboardState(saved);
    if (FAILED(device->Present(nullptr, nullptr, nullptr, nullptr))) return 27;
    if (input_enabled() || input_changes() != 3) return 28;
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
