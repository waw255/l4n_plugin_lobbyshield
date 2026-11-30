#pragma once
#include <windows.h>
#include <imm.h>
#include <string>

namespace lobbyscreening {

using ImeReadComposition = LONG (WINAPI*)(HIMC, DWORD, LPVOID, DWORD);
bool read_ime_result(HIMC context, std::wstring& result, ImeReadComposition read = ImmGetCompositionStringW);

class ImeSession {
public:
    void update(HWND window, bool active);
private:
    HIMC attached_ = nullptr;
    HIMC owned_ = nullptr;
};

}
