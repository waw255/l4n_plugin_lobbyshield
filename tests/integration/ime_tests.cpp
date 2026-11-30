#include "ui/input/ime.h"
#include <cassert>
#include <cstring>
#include <string>

namespace {
int read_mode = 0;
const std::wstring committed = L"中文龘";

LONG WINAPI fake_read(HIMC, DWORD index, LPVOID buffer, DWORD capacity) {
    assert(index == GCS_RESULTSTR);
    if (read_mode == 1) return IMM_ERROR_NODATA;
    if (read_mode == 2) return 3;
    const LONG size = static_cast<LONG>(committed.size() * sizeof(wchar_t));
    if (!buffer) return read_mode == 3 ? 65538 : size;
    if (read_mode == 4) return IMM_ERROR_GENERAL;
    assert(capacity == static_cast<DWORD>(size));
    std::memcpy(buffer, committed.data(), static_cast<std::size_t>(size));
    return size;
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    return DefWindowProcW(window, message, wparam, lparam);
}

HIMC context_of(HWND window) {
    HIMC context = ImmGetContext(window);
    if (context) ImmReleaseContext(window, context);
    return context;
}
}

int main() {
    std::wstring result = L"old";
    HIMC fake_context = reinterpret_cast<HIMC>(1);
    assert(!lobbyscreening::read_ime_result(nullptr, result, fake_read) && result.empty());
    assert(lobbyscreening::read_ime_result(fake_context, result, fake_read) && result == committed);
    for (read_mode = 1; read_mode <= 4; ++read_mode) {
        result = L"old";
        assert(!lobbyscreening::read_ime_result(fake_context, result, fake_read) && result.empty());
    }

    WNDCLASSW window_class{};
    window_class.lpfnWndProc = window_proc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = L"LobbyScreeningImeTest";
    assert(RegisterClassW(&window_class));
    HWND window = CreateWindowW(window_class.lpszClassName, L"", WS_OVERLAPPEDWINDOW,
                                0, 0, 300, 200, nullptr, nullptr, window_class.hInstance, nullptr);
    assert(window);
    HIMC original = context_of(window);
    if (original) {
        lobbyscreening::ImeSession existing;
        existing.update(window, true);
        assert(context_of(window) == original);
        existing.update(window, false);
        assert(context_of(window) == original);

        ImmAssociateContext(window, nullptr);
        assert(!context_of(window));
        lobbyscreening::ImeSession temporary;
        temporary.update(window, true);
        assert(context_of(window));
        temporary.update(window, false);
        assert(!context_of(window));

        temporary.update(window, true);
        HIMC external = ImmCreateContext();
        if (external) {
            ImmAssociateContext(window, external);
            assert(context_of(window) == external);
            temporary.update(window, false);
            assert(context_of(window) == external);
            ImmAssociateContext(window, nullptr);
            ImmDestroyContext(external);
        } else temporary.update(window, false);
        ImmAssociateContext(window, original);
        assert(context_of(window) == original);
    }
    DestroyWindow(window);
    UnregisterClassW(window_class.lpszClassName, window_class.hInstance);
    return 0;
}
